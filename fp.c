/* fp.c — 파트 C: 지문 센서 JM-101B (AS608 호환)
 *
 *  배선: PD2 = RXD1 ← 센서 2번(TX),  PD3 = TXD1 → 센서 3번(RX)
 *        센서 1번(Vi) → 5V,  센서 4번 → GND,  5~8번 연결 안 함
 *  통신: USART1, 57600bps 8N1 (16MHz에서 U2X=1, UBRR1=34)
 *
 *  메인 루프는 절대 기다리지 않는다.
 *   - 송신·수신 모두 인터럽트 + 링버퍼
 *   - 명령 1개 보내고 → fp_task()가 부를 때마다 응답이 왔는지만 확인
 *   - 1초 안에 응답이 없으면 센서 오류로 보고 3초 뒤 다시 연결 시도
 *
 *  인증 흐름 (문이 LOCKED일 때만, FP_POLL_MS마다):
 *    GenImg ─ 02(손가락 없음) → 대기
 *           └ 00 → Img2Tz(버퍼1) → Search(버퍼1, 0번부터 16칸)
 *                    ├ 00 → 결과 = 찾은 번호(user_id)
 *                    └ 09 → 결과 = AUTH_FAIL
 *    결과를 낸 뒤에는 손가락을 뗄 때까지(GenImg = 02) 다음 인증을 안 함
 *    → 손가락을 오래 대고 있어도 실패가 한 번만 세짐
 *
 *  등록 흐름 (관리자 메뉴에서 fp_enroll_start):
 *    GenImg → Img2Tz(1) → 손 떼기 확인 → GenImg → Img2Tz(2) → RegModel → Store(1, id)
 *
 *  명령·응답 형식: ZFM User Manual V1.5 (Adafruit에서 받은 매뉴얼)
 */
#include "config.h"
#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/atomic.h>
#include <stdio.h>
#include "tick.h"
#include "iface.h"
#include "door.h"
#include "fp.h"

/* ---------- 설정 ---------- */
#define FP_BAUD        57600UL
#define FP_UBRR        ((F_CPU + 4UL * FP_BAUD) / (8UL * FP_BAUD) - 1UL)  /* U2X=1, 반올림 → 16MHz: 34 */
#define FP_TIMEOUT_MS  1000      /* 명령 하나의 응답 대기 한도 */
#define FP_POLL_MS     300       /* 손가락 확인 주기 (확인할 때마다 센서 불이 잠깐 켜짐) */
#define FP_BOOT_MS     500       /* 전원 켜진 뒤 센서 준비 시간 */
#define FP_RETRY_MS    3000      /* 센서 응답 없을 때 다시 연결 시도 간격 */
#define FP_ENROLL_MS   15000     /* 등록 단계마다 손가락을 기다리는 한도 */

/* ---------- 명령 코드 ---------- */
#define CMD_GENIMG     0x01      /* 지문 촬영 */
#define CMD_IMG2TZ     0x02      /* 촬영한 이미지 → 특징점 (버퍼 1 또는 2) */
#define CMD_SEARCH     0x04      /* 버퍼의 특징점으로 저장된 지문 검색 */
#define CMD_REGMODEL   0x05      /* 버퍼 1, 2를 합쳐 템플릿 만들기 */
#define CMD_STORE      0x06      /* 템플릿을 지정 번호에 저장 */
#define CMD_DELETE     0x0C      /* 지정 번호 지문 삭제 */
#define CMD_SYSPARA    0x0F      /* 시스템 정보 (센서 살아 있는지 확인용) */

/* ---------- 확인 코드 (응답 첫 바이트) ---------- */
#define ACK_OK         0x00
#define ACK_NOFINGER   0x02
#define ACK_NOTFOUND   0x09

/* =====================================================
 * 1. USART1 + 링버퍼
 * ===================================================== */
#define RXQ_SIZE 64              /* 2의 거듭제곱이어야 함 */
#define TXQ_SIZE 32              /* 명령 패킷 최대 17바이트 */

static volatile uint8_t rxq[RXQ_SIZE];
static volatile uint8_t rx_head = 0;     /* 인터럽트가 씀 */
static volatile uint8_t rx_tail = 0;     /* 메인이 씀 */
static volatile uint8_t txq[TXQ_SIZE];
static volatile uint8_t tx_head = 0;     /* 메인이 씀 */
static volatile uint8_t tx_tail = 0;     /* 인터럽트가 씀 */

ISR(USART1_RX_vect)
{
    uint8_t c = UDR1;
    uint8_t next = (uint8_t)((rx_head + 1) & (RXQ_SIZE - 1));
    if (next != rx_tail) {               /* 가득 차면 버림 */
        rxq[rx_head] = c;
        rx_head = next;
    }
}

ISR(USART1_UDRE_vect)
{
    if (tx_tail != tx_head) {
        UDR1 = txq[tx_tail];
        tx_tail = (uint8_t)((tx_tail + 1) & (TXQ_SIZE - 1));
    } else {
        UCSR1B &= (uint8_t)~(1 << UDRIE1);   /* 보낼 것 없으면 인터럽트 끔 */
    }
}

static void tx_put(uint8_t c)
{
    uint8_t next = (uint8_t)((tx_head + 1) & (TXQ_SIZE - 1));
    if (next == tx_tail) return;         /* 응답을 받은 뒤에만 보내므로 실제로는 안 일어남 */
    txq[tx_head] = c;
    tx_head = next;
}

/* =====================================================
 * 2. 응답 패킷 해석
 *    EF 01 | 주소 4 | 07 | 길이 2 | 확인코드 + 데이터 | 체크섬 2
 *    체크섬 = 07 + 길이 2바이트 + 확인코드 + 데이터 (하위 16비트)
 * ===================================================== */
#define RESP_MAX 20

static uint8_t  ps = 0;                  /* 해석 단계 */
static uint8_t  pi = 0;                  /* 단계 안에서 센 바이트 수 */
static uint16_t plen = 0, psum = 0, pchk = 0;
static uint8_t  resp[RESP_MAX];          /* resp[0] = 확인코드, 그 뒤 데이터 */
static uint8_t  resp_ok = 0;

static void parse_byte(uint8_t c)
{
    switch (ps) {
    case 0:                              /* 헤더 EF 찾기 */
        if (c == 0xEF) ps = 1;
        break;
    case 1:                              /* 헤더 01 */
        if (c == 0x01)      { ps = 2; pi = 0; }
        else if (c == 0xEF) ps = 1;
        else                ps = 0;
        break;
    case 2:                              /* 주소 4바이트 건너뜀 */
        if (++pi >= 4) ps = 3;
        break;
    case 3:                              /* 패킷 종류: 응답(07)만 받음 */
        if (c == 0x07) { psum = c; ps = 4; }
        else           ps = 0;
        break;
    case 4:                              /* 길이 상위 */
        plen = (uint16_t)c << 8;
        psum += c;
        ps = 5;
        break;
    case 5:                              /* 길이 하위 */
        plen |= c;
        psum += c;
        if (plen < 3 || plen > RESP_MAX + 2) { ps = 0; break; }
        pi = 0;
        ps = 6;
        break;
    case 6:                              /* 확인코드 + 데이터 */
        resp[pi++] = c;
        psum += c;
        if (pi >= plen - 2) ps = 7;
        break;
    case 7:                              /* 체크섬 상위 */
        pchk = (uint16_t)c << 8;
        ps = 8;
        break;
    case 8:                              /* 체크섬 하위 → 검증 */
        pchk |= c;
        if (pchk == psum) resp_ok = 1;   /* 틀리면 버림 → 결국 타임아웃 처리 */
        ps = 0;
        break;
    }
}

/* =====================================================
 * 3. 명령 보내기 / 응답 확인
 * ===================================================== */
#define R_WAIT    0
#define R_OK      1
#define R_TIMEOUT 2

static uint32_t cmd_t0 = 0;

static void send_cmd(uint8_t ins, const uint8_t *prm, uint8_t n)
{
    uint16_t len = (uint16_t)(n + 3);    /* 명령 1 + 파라미터 n + 체크섬 2 */
    uint16_t sum = (uint16_t)(0x01 + (len >> 8) + (len & 0xFF) + ins);
    uint8_t i;

    rx_tail = rx_head;                   /* 이전에 남은 바이트 버리기 */
    ps = 0;
    resp_ok = 0;

    tx_put(0xEF); tx_put(0x01);                          /* 헤더 */
    tx_put(0xFF); tx_put(0xFF); tx_put(0xFF); tx_put(0xFF);  /* 주소 */
    tx_put(0x01);                                        /* 명령 패킷 */
    tx_put((uint8_t)(len >> 8)); tx_put((uint8_t)len);
    tx_put(ins);
    for (i = 0; i < n; i++) {
        tx_put(prm[i]);
        sum += prm[i];
    }
    tx_put((uint8_t)(sum >> 8)); tx_put((uint8_t)sum);

    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { UCSR1B |= (1 << UDRIE1); }  /* 송신 시작 */
    cmd_t0 = millis();
}

static uint8_t poll_resp(void)
{
    while (!resp_ok && rx_tail != rx_head) {
        uint8_t c = rxq[rx_tail];
        rx_tail = (uint8_t)((rx_tail + 1) & (RXQ_SIZE - 1));
        parse_byte(c);
    }
    if (resp_ok) { resp_ok = 0; return R_OK; }
    if ((uint32_t)(millis() - cmd_t0) >= FP_TIMEOUT_MS) return R_TIMEOUT;
    return R_WAIT;
}

static void cmd_genimg(void)          { send_cmd(CMD_GENIMG, (const uint8_t *)0, 0); }
static void cmd_img2tz(uint8_t buf)   { send_cmd(CMD_IMG2TZ, &buf, 1); }
static void cmd_regmodel(void)        { send_cmd(CMD_REGMODEL, (const uint8_t *)0, 0); }
static void cmd_syspara(void)         { send_cmd(CMD_SYSPARA, (const uint8_t *)0, 0); }
static void cmd_search(void)
{
    uint8_t p[5] = { 1, 0x00, 0x00, 0x00, FP_MAX_USERS };   /* 버퍼1, 시작 0, 개수 16 */
    send_cmd(CMD_SEARCH, p, 5);
}
static void cmd_store(uint8_t id)
{
    uint8_t p[3] = { 1, 0x00, id };                          /* 버퍼1 → id번 칸 */
    send_cmd(CMD_STORE, p, 3);
}
static void cmd_delete(uint8_t id)
{
    uint8_t p[4] = { 0x00, id, 0x00, 0x01 };                 /* id번부터 1개 */
    send_cmd(CMD_DELETE, p, 4);
}

/* =====================================================
 * 4. 상태머신
 * ===================================================== */
typedef enum {
    S_BOOT, S_BOOT_W, S_ERR,             /* 센서 연결 확인 */
    S_IDLE,                              /* 대기 */
    S_DELAY,                             /* FP_POLL_MS 기다렸다가 GenImg */
    S_A_IMG, S_A_TZ, S_A_SRCH,           /* 인증 */
    S_LIFT,                              /* 손가락 뗄 때까지 */
    S_E_IMG1, S_E_TZ1, S_E_LIFT,         /* 등록 */
    S_E_IMG2, S_E_TZ2, S_E_REG, S_E_STORE,
    S_D_DEL                              /* 삭제 */
} FpState;

static FpState  st = S_BOOT;
static FpState  after_delay = S_IDLE;
static uint32_t t_mark = 0;
static uint32_t enr_t0 = 0;

static uint8_t  online  = 0;
static uint8_t  scan_on = 1;
static int8_t   res_val = AUTH_NONE;     /* 아직 door가 안 가져간 인증 결과 */

static uint8_t  enr_req = 0, enr_id = 0;
static FpEnrollState enr_st = FP_ENR_IDLE;

static uint8_t  del_req = 0, del_id = 0;
static int8_t   del_res = -1;

static char     msg[17] = "";

static void set_msg(const char *s) { snprintf(msg, sizeof msg, "%s", s); }

static uint8_t enroll_busy(void)
{
    return enr_st == FP_ENR_PLACE1 || enr_st == FP_ENR_REMOVE ||
           enr_st == FP_ENR_PLACE2 || enr_st == FP_ENR_SAVING;
}

/* FP_POLL_MS 뒤에 GenImg를 보내고, 그 응답은 next 상태에서 받기 */
static void genimg_later(FpState next)
{
    after_delay = next;
    t_mark = millis();
    st = S_DELAY;
}

static void enroll_fail(const char *why)
{
    enr_st = FP_ENR_FAIL;
    set_msg(why);
    t_mark = millis();
    st = S_IDLE;
}

static void comm_error(void)
{
    if (st == S_D_DEL) del_res = 0;
    if (enroll_busy()) enr_st = FP_ENR_FAIL;
    online = 0;
    set_msg("FP sensor error");
    t_mark = millis();
    st = S_ERR;
}

void fp_task(void)
{
    uint8_t  r, ack = 0xFF;
    uint32_t now = millis();

    /* 응답을 기다리는 상태면 먼저 응답이 왔는지 확인 */
    switch (st) {
    case S_BOOT_W: case S_A_IMG: case S_A_TZ: case S_A_SRCH: case S_LIFT:
    case S_E_IMG1: case S_E_TZ1: case S_E_LIFT: case S_E_IMG2: case S_E_TZ2:
    case S_E_REG: case S_E_STORE: case S_D_DEL:
        r = poll_resp();
        if (r == R_WAIT) return;                  /* 아직 안 옴 → 바로 리턴 */
        if (r == R_TIMEOUT) { comm_error(); return; }
        ack = resp[0];
        break;
    default:
        break;
    }

    switch (st) {
    /* ---------- 센서 연결 확인 ---------- */
    case S_BOOT:
        if (now < FP_BOOT_MS) break;
        cmd_syspara();
        st = S_BOOT_W;
        break;

    case S_BOOT_W:
        if (ack == ACK_OK) {
            online = 1;
            set_msg("");
            t_mark = now;
            st = S_IDLE;
        } else {
            comm_error();
        }
        break;

    case S_ERR:
        if ((uint32_t)(now - t_mark) >= FP_RETRY_MS) st = S_BOOT;
        break;

    /* ---------- 대기 ---------- */
    case S_IDLE:
        if (enr_req) {                            /* 등록 요청이 최우선 */
            enr_req = 0;
            enr_t0 = now;
            set_msg("Place finger");
            cmd_genimg();
            st = S_E_IMG1;
            break;
        }
        if (del_req) {
            del_req = 0;
            cmd_delete(del_id);
            st = S_D_DEL;
            break;
        }
        if (!scan_on || door_state() != ST_LOCKED) break;   /* 잠김 상태에서만 인증 */
        if ((uint32_t)(now - t_mark) < FP_POLL_MS) break;
        t_mark = now;
        cmd_genimg();
        st = S_A_IMG;
        break;

    case S_DELAY:
        if ((uint32_t)(now - t_mark) < FP_POLL_MS) break;
        cmd_genimg();
        st = after_delay;
        break;

    /* ---------- 인증 ---------- */
    case S_A_IMG:
        if (ack == ACK_OK) { cmd_img2tz(1); st = S_A_TZ; }
        else               { t_mark = now; st = S_IDLE; }   /* 손가락 없음 → 다음 주기 */
        break;

    case S_A_TZ:
        if (ack == ACK_OK) { cmd_search(); st = S_A_SRCH; }
        else               { t_mark = now; st = S_IDLE; }   /* 지문이 흐림 → 다시 찍기 */
        break;

    case S_A_SRCH:
        if (ack == ACK_OK) {
            uint16_t page = (uint16_t)(((uint16_t)resp[1] << 8) | resp[2]);
            res_val = (page < FP_MAX_USERS) ? (int8_t)page : AUTH_FAIL;
        } else if (ack == ACK_NOTFOUND) {
            res_val = AUTH_FAIL;
        } else {
            t_mark = now; st = S_IDLE;            /* 그 밖의 오류 → 결과 없이 다시 */
            break;
        }
        genimg_later(S_LIFT);                     /* 손가락 뗄 때까지 다음 인증 안 함 */
        break;

    case S_LIFT:
        if (ack == ACK_NOFINGER) { t_mark = now; st = S_IDLE; }
        else                     genimg_later(S_LIFT);
        break;

    /* ---------- 등록 ---------- */
    case S_E_IMG1:
        if (ack == ACK_OK)                                   { cmd_img2tz(1); st = S_E_TZ1; }
        else if ((uint32_t)(now - enr_t0) >= FP_ENROLL_MS)   enroll_fail("Timeout");
        else                                                 genimg_later(S_E_IMG1);
        break;

    case S_E_TZ1:
        if (ack == ACK_OK) {
            enr_st = FP_ENR_REMOVE;
            set_msg("Remove finger");
            enr_t0 = now;
            genimg_later(S_E_LIFT);
        } else {
            set_msg("Bad image,again");
            genimg_later(S_E_IMG1);
        }
        break;

    case S_E_LIFT:
        if (ack == ACK_NOFINGER) {
            enr_st = FP_ENR_PLACE2;
            set_msg("Place again");
            enr_t0 = now;
            genimg_later(S_E_IMG2);
        } else if ((uint32_t)(now - enr_t0) >= FP_ENROLL_MS) {
            enroll_fail("Timeout");
        } else {
            genimg_later(S_E_LIFT);
        }
        break;

    case S_E_IMG2:
        if (ack == ACK_OK)                                   { cmd_img2tz(2); st = S_E_TZ2; }
        else if ((uint32_t)(now - enr_t0) >= FP_ENROLL_MS)   enroll_fail("Timeout");
        else                                                 genimg_later(S_E_IMG2);
        break;

    case S_E_TZ2:
        if (ack == ACK_OK) {
            enr_st = FP_ENR_SAVING;
            set_msg("Saving...");
            cmd_regmodel();
            st = S_E_REG;
        } else {
            set_msg("Bad image,again");
            genimg_later(S_E_IMG2);
        }
        break;

    case S_E_REG:
        if (ack == ACK_OK) { cmd_store(enr_id); st = S_E_STORE; }
        else               enroll_fail("Not same finger");   /* 두 번 찍은 지문이 다름 */
        break;

    case S_E_STORE:
        if (ack == ACK_OK) {
            enr_st = FP_ENR_DONE;
            set_msg("Enroll OK");
            genimg_later(S_LIFT);                 /* 손 떼기 전에 바로 인증되지 않게 */
        } else {
            enroll_fail("Save failed");
        }
        break;

    /* ---------- 삭제 ---------- */
    case S_D_DEL:
        del_res = (ack == ACK_OK) ? 1 : 0;
        t_mark = now;
        st = S_IDLE;
        break;
    }
}

/* =====================================================
 * 5. 공개 함수
 * ===================================================== */
void fp_init(void)
{
    UBRR1H = (uint8_t)(FP_UBRR >> 8);
    UBRR1L = (uint8_t)FP_UBRR;
    UCSR1A = (1 << U2X1);                                   /* 배속 모드 */
    UCSR1C = (1 << UCSZ11) | (1 << UCSZ10);                 /* 8N1 */
    UCSR1B = (1 << RXEN1) | (1 << TXEN1) | (1 << RXCIE1);   /* 수신 인터럽트 ON */
    PORTD |= (1 << PD2);         /* 센서가 빠져도 RX 핀이 떠서 잡음을 받지 않게 풀업 */
    st = S_BOOT;
}

int8_t fp_result(void)
{
    int8_t r = res_val;
    res_val = AUTH_NONE;                          /* 한 번만 돌려줌 */
    return r;
}

uint8_t fp_online(void)          { return online; }
void    fp_scan_enable(uint8_t on) { scan_on = on ? 1 : 0; }
const char *fp_msg(void)         { return msg; }

uint8_t fp_enroll_start(uint8_t id)
{
    if (id >= FP_MAX_USERS || !online || enroll_busy() || del_req || st == S_D_DEL) return 0;
    enr_id  = id;
    enr_req = 1;
    enr_st  = FP_ENR_PLACE1;
    set_msg("Place finger");
    return 1;
}

FpEnrollState fp_enroll_state(void) { return enr_st; }

void fp_enroll_cancel(void)
{
    enr_req = 0;
    if (enroll_busy()) enr_st = FP_ENR_IDLE;
    set_msg("");
    if ((st >= S_E_IMG1 && st <= S_E_STORE) ||
        (st == S_DELAY && after_delay >= S_E_IMG1 && after_delay <= S_E_STORE)) {
        t_mark = millis();
        st = S_IDLE;                              /* 늦게 온 응답은 다음 명령 때 버려짐 */
    }
}

uint8_t fp_delete_start(uint8_t id)
{
    if (id >= FP_MAX_USERS || !online || del_req || st == S_D_DEL || enroll_busy()) return 0;
    del_id  = id;
    del_req = 1;
    del_res = -1;
    return 1;
}

int8_t fp_delete_result(void)
{
    int8_t r = del_res;
    if (r >= 0) del_res = -1;
    return r;
}
