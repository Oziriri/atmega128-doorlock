/* bt.c — 파트 E: 블루투스(HC-06) 명령 처리, USART0 9600bps 8N1
 *
 * ============================================================================
 *  1. 하드웨어
 * ============================================================================
 *   HC-06 TXD → PE0(RXD0)            : 3.3V 신호지만 AVR이 HIGH로 인식함 (그냥 연결)
 *   PE1(TXD0) → 1kΩ → HC-06 RXD      : HC-06 RXD는 3.3V 입력이라 분압
 *   HC-06 RXD → 2kΩ → GND              (5V × 2k/(1k+2k) ≈ 3.3V)
 *   HC-06 VCC → 5V, GND → GND
 *
 *   주의: PE0/PE1은 ISP(PDI/PDO) 핀과 같다 → 구울 때는 HC-06 TXD 선(→PE0)을 빼고 굽기.
 *         (VCC만 빼면 HC-06 TXD가 PDI 선을 붙잡아서 굽기가 실패할 수 있음)
 *         보드 내장 CP2102가 USART0에 물려 있으면 HC-06 TX와 충돌할 수 있음(확인 필요).
 *
 * ============================================================================
 *  2. 명령 프로토콜 (CLAUDE.md 6장 표 기준)
 * ============================================================================
 *   - 명령은 '$'로 시작하고 CR 또는 LF로 끝난다 (터미널 앱 줄끝 설정 아무거나 OK)
 *   - '$'가 오면 그때부터 새 줄로 본다 → 연결 순간 들어오는 쓰레기 문자는 자동으로 버려짐
 *   - 응답은 한 줄씩, 끝은 "\r\n"
 *
 *   $OPEN,<PIN>                  관리자 PIN 확인 후 원격 열기
 *        → OK            열림 (기록: 관리자 id, BT, OK / 실패 횟수 0으로 초기화)
 *        → ERR,PIN       PIN 틀림 (기록: ?, BT, FAIL / 실패 횟수 +1, 5회면 LOCKOUT)
 *        → ERR,AUTH      맞는 PIN이지만 관리자 아님 (기록: 그 id, BT, DENY / 실패 횟수 X)
 *        → ERR,LOCKOUT   잠금 중이라 거부 (PIN 확인 안 함, 기록 X — 키패드와 같음)
 *        → ERR,BUSY      문이 LOCKED가 아님(열리는 중/열림/닫히는 중) → 거부
 *
 *   $STATUS                      현재 상태
 *        → ST,<상태>,<실패횟수>,<MM/DD hh:mm>     예) ST,LOCKED,0,12/08 19:15
 *          상태 = LOCKED / OPENING / OPEN / CLOSING / LOCKOUT
 *          시각 끝에 '?' = RTC가 아직 시각을 안 맞춘 상태(OSF), "--/-- --:--" = RTC 응답 없음
 *
 *   $LOG,<N>,<PIN>               최근 기록 N건 (N = 1~999, 저장된 것보다 많으면 있는 만큼)
 *        → L,<번호>,<MM/DD hh:mm:ss>,<id>,<수단>,<결과>   × N줄 (번호 1 = 가장 최근)
 *          id = 사용자 번호, '?' = 알 수 없는 사용자(틀린 PIN/지문)
 *          수단 = PIN / FP / BT,  결과 = OK / FAIL / DENY(시간 외 거부 또는 BT 권한 없음)
 *        → END                       마지막에 항상
 *
 *   $TIME,<YYMMDDhhmm[ss]>,<PIN> RTC 시각 설정 (초는 생략 가능 → 0초)
 *        → OK
 *        → ERR,TIME      없는 날짜(2/30 등)거나 RTC 응답 없음
 *
 *   $HOURS,<id>,<PIN>            사용자 id의 출입 가능 시간 보기
 *   $HOURS,<id>,<SS>,<EE>,<PIN>  SS시부터 EE시 "전까지"만 출입 허용 (0~23, 자정 넘김 OK: 22,6)
 *   $HOURS,<id>,ANY,<PIN>        시간 제한 없애기
 *        → HOURS,1,09,18             보기 결과 (ANY = 제한 없음, ADMIN = 관리자라 항상 허용)
 *        → OK,HOURS,1,09,18          설정 완료 (EEPROM 저장 → 전원 꺼도 유지)
 *        → ERR,USER      없는 사용자 번호
 *        → ERR,ADMIN     관리자는 시간 제한이 적용되지 않으므로 설정 안 함
 *        → ERR,FMT       id 0~15 아님, 시각 0~23 아님, SS == EE
 *        예) $HOURS,1,9,18,4567  → ID1은 09:00~17:59에만 열림
 *        시각을 맞추지 않은 상태(RTC NOT SET)에서는 시간 제한 있는 사용자는 거부됨 (RTC_FAIL_ALLOW)
 *
 *   공통 오류
 *        → ERR,CMD       모르는 명령
 *        → ERR,FMT       형식이 틀림 (필드 수, 숫자 아님, 줄이 너무 김)
 *        → ERR,PIN / ERR,AUTH / ERR,LOCKOUT   ($LOG, $TIME, $HOURS도 $OPEN과 같은 규칙)
 *
 *   PIN이 들어가는 명령($OPEN/$LOG/$TIME/$HOURS)에서 PIN이 틀리면:
 *     - 문이 LOCKED일 때   → 키패드·지문과 같은 실패 횟수에 더함 + 기록(BT, FAIL)
 *     - 문이 열려 있는 동안 → 기록(BT, FAIL)만 남김 (키패드도 이때는 횟수 안 셈)
 *
 * ============================================================================
 *  3. 구조 (논블로킹)
 * ============================================================================
 *   수신: USART0_RX 인터럽트가 받은 바이트를 rx 링버퍼에 넣기만 함
 *   송신: tx 링버퍼에 넣고 UDRE 인터럽트가 한 바이트씩 내보냄
 *   bt_task(): 메인 루프에서 매번 호출. rx 버퍼에서 한 줄을 모으고, 다 모이면 명령 처리.
 *              응답 한 줄(REPLY_MAX)이 들어갈 자리가 tx 버퍼에 있을 때만 처리 → 절대 안 기다림
 *   $LOG 여러 줄은 tx 버퍼에 자리가 날 때마다 몇 줄씩 넣는다 (9600bps ≈ 1ms/글자)
 *
 *   main.c는 안 고침: 첫 bt_task() 호출 때 bt_init()을 스스로 부른다.
 *
 *   (원래 D 팀원이 만든 bt.c는 bt_D_original.txt로 보관.
 *    링버퍼·기록 전송 방식은 그 코드 구조를 그대로 가져왔고, 명령 형식만 문서대로 바꿈)
 */
#include "config.h"
#include <stdio.h>
#include <string.h>
#include <avr/io.h>
#include <avr/interrupt.h>
#include "iface.h"
#include "store.h"
#include "rtc.h"
#include "door.h"

/* ---------------------------------------------------------------------------
 *  설정값
 * ------------------------------------------------------------------------- */
#define BT_BAUD      9600UL
/* U2X=0일 때 UBRR = F_CPU/(16*BAUD) - 1. 반올림해서 계산 → 16MHz면 103 (오차 0.2%) */
#define BT_UBRR      ((F_CPU + 8UL * BT_BAUD) / (16UL * BT_BAUD) - 1UL)

#define RX_SIZE      64      /* 수신 링버퍼 크기. 2의 거듭제곱이어야 & 연산으로 감을 수 있음 */
#define TX_SIZE      128     /* 송신 링버퍼 크기. 2의 거듭제곱 */
#define LINE_MAX     40      /* 명령 한 줄 최대 길이. 가장 긴 명령 "$TIME,261208191500,12345678" = 27자 */
#define REPLY_MAX    48      /* 응답 한 줄 최대 길이 (+\r\n). tx 버퍼에 이만큼 비어 있어야 다음 처리 */
#define LOG_N_MAX    999     /* $LOG N 상한 (실제로는 log_count()=최대 480으로 다시 잘림) */

_Static_assert((RX_SIZE & (RX_SIZE - 1)) == 0, "RX_SIZE must be power of 2");
_Static_assert((TX_SIZE & (TX_SIZE - 1)) == 0, "TX_SIZE must be power of 2");
_Static_assert(TX_SIZE <= 256 && RX_SIZE <= 256, "uint8_t index");
_Static_assert(REPLY_MAX + 2 < TX_SIZE, "reply must fit in tx buffer");

/* door.c에 있는 파트 E용 함수 (door.h에 선언 추가함) */
/*   uint8_t door_remote_open(uint8_t user_id);   LOCKED일 때 원격 열기, 열리면 1 */
/*   void    door_report_fail(uint8_t method);    LOCKED일 때만 실패 횟수 +1 & 기록 */

/* ===========================================================================
 *  1. 수신 링버퍼 — 인터럽트가 채우고(head), bt_task가 꺼낸다(tail)
 *     head/tail이 1바이트라 읽기·쓰기가 원자적 → cli() 필요 없음
 * ========================================================================= */
static volatile uint8_t rx_buf[RX_SIZE];
static volatile uint8_t rx_head;          /* ISR만 씀: 다음에 넣을 자리 */
static volatile uint8_t rx_tail;          /* bt_task만 씀: 다음에 꺼낼 자리 */

ISR(USART0_RX_vect)
{
    uint8_t st = UCSR0A;                  /* UDR0 읽기 전에 오류 플래그 먼저 읽어야 함 */
    uint8_t c  = UDR0;                    /* UDR0를 읽어야 인터럽트 플래그가 꺼짐 (오류여도 반드시 읽기) */
    uint8_t n  = (uint8_t)((rx_head + 1) & (RX_SIZE - 1));

    if (st & ((1 << FE0) | (1 << DOR0))) return;   /* 프레임 오류(잡음)·오버런 바이트는 버림 */
    if (n != rx_tail) {                   /* 버퍼가 꽉 차면 새 바이트는 버림 */
        rx_buf[rx_head] = c;
        rx_head = n;
    }
}

/* ===========================================================================
 *  2. 송신 링버퍼 — bt_task가 채우고(head), UDRE 인터럽트가 비운다(tail)
 *     UDRE 인터럽트: "UDR0가 비어서 다음 글자를 넣을 수 있음"일 때 계속 발생
 *     → 보낼 게 없으면 UDRIE0를 꺼 둬야 인터럽트가 무한 반복되지 않음
 * ========================================================================= */
static volatile uint8_t tx_buf[TX_SIZE];
static volatile uint8_t tx_head;          /* bt_task만 씀 */
static volatile uint8_t tx_tail;          /* ISR만 씀 */

ISR(USART0_UDRE_vect)
{
    if (tx_tail == tx_head) {             /* 다 보냄 → UDRE 인터럽트 끔 */
        UCSR0B &= (uint8_t)~(1 << UDRIE0);
        return;
    }
    UDR0 = tx_buf[tx_tail];
    tx_tail = (uint8_t)((tx_tail + 1) & (TX_SIZE - 1));
}

/* tx 버퍼 남은 자리 (한 칸은 꽉 참/빔 구분용으로 비워 두므로 -1) */
static uint8_t tx_free(void)
{
    return (uint8_t)((tx_tail - tx_head - 1) & (TX_SIZE - 1));
}

/* 문자열을 tx 버퍼에 넣고 송신 시작. 기다리지 않음.
 * 호출하는 쪽에서 tx_free() >= REPLY_MAX를 먼저 확인하므로 넘칠 일은 거의 없음
 * (그래도 넘치면 뒷부분을 버리고 리턴 — 멈추는 것보다 나음) */
static void tx_str(const char *s)
{
    uint8_t n;
    while (*s) {
        n = (uint8_t)((tx_head + 1) & (TX_SIZE - 1));
        if (n == tx_tail) break;
        tx_buf[tx_head] = (uint8_t)*s++;
        tx_head = n;
    }
    UCSR0B |= (1 << UDRIE0);              /* UDRE 인터럽트 켬 → ISR이 알아서 보냄 */
}

/* 한 줄 응답 (끝에 CR LF) */
static void tx_line(const char *s)
{
    tx_str(s);
    tx_str("\r\n");
}

/* ===========================================================================
 *  3. 상태 변수
 * ========================================================================= */
static uint8_t  inited;                   /* bt_init() 했는지 */

static char     line[LINE_MAX + 1];       /* 모으는 중인 명령 한 줄 ('$' 포함) */
static uint8_t  line_len;                 /* 지금까지 모은 글자 수 */
static uint8_t  line_on;                  /* '$'를 받아서 명령을 모으는 중이면 1 */
static uint8_t  line_bad;                 /* 줄이 LINE_MAX를 넘음 → 줄 끝에서 ERR,FMT */
static uint8_t  line_ready;               /* 한 줄 완성, 처리 대기 */

static uint16_t log_idx;                  /* $LOG: 다음에 보낼 기록 번호 (0 = 가장 최근) */
static uint16_t log_left;                 /* $LOG: 남은 줄 수. 0이 아니면 전송 중 */

/* ===========================================================================
 *  4. 초기화 (USART0, 9600 8N1, 수신 인터럽트 ON)
 * ========================================================================= */
static void bt_init(void)
{
    DDRE  &= (uint8_t)~(1 << PE0);        /* PE0(RXD0) 입력 */
    PORTE |= (1 << PE0);                  /* 내부 풀업: HC-06을 안 꽂았을 때 잡음으로 쓰레기 수신 방지 */

    UBRR0H = (uint8_t)(BT_UBRR >> 8);
    UBRR0L = (uint8_t)BT_UBRR;            /* 16MHz → 103 */
    UCSR0A = 0;                           /* U2X0 = 0 (일반 속도) */
    UCSR0C = (1 << UCSZ01) | (1 << UCSZ00);   /* 비동기, 패리티 없음, 정지 1비트, 8비트 */
    UCSR0B = (1 << RXEN0) | (1 << TXEN0) | (1 << RXCIE0);   /* 수신·송신 켬, 수신 인터럽트 켬 */

    rx_head = rx_tail = 0;
    tx_head = tx_tail = 0;
    line_len = line_on = line_bad = line_ready = 0;
    log_left = 0;
    inited = 1;
}

/* ===========================================================================
 *  5. 도우미 함수
 * ========================================================================= */

/* 쉼표로 나눔 (원본 문자열의 ','를 '\0'로 바꿈). 필드 개수 반환.
 * max개를 넘는 쉼표는 마지막 필드 안에 그대로 남음 → 필드 수 검사로 걸러짐 */
static uint8_t split(char *s, char *f[], uint8_t max)
{
    uint8_t n = 0;
    f[n++] = s;
    for (; *s && n < max; s++) {
        if (*s == ',') {
            *s = '\0';
            f[n++] = s + 1;
        }
    }
    return n;
}

/* 두 자리 숫자 "07" → 7. 숫자가 아니면 0 반환 (성공 1) */
static uint8_t dig2(const char *s, uint8_t *v)
{
    if (s[0] < '0' || s[0] > '9' || s[1] < '0' || s[1] > '9') return 0;
    *v = (uint8_t)((s[0] - '0') * 10 + (s[1] - '0'));
    return 1;
}

/* 1~2자리 숫자 "7" 또는 "07" → 7 (성공 1) */
static uint8_t num2(const char *s, uint8_t *v)
{
    if (s[0] < '0' || s[0] > '9') return 0;
    if (s[1] == '\0') { *v = (uint8_t)(s[0] - '0'); return 1; }
    if (s[2] != '\0') return 0;
    return dig2(s, v);
}

/* 1~3자리 양의 정수. 숫자 아니거나 0이거나 너무 길면 0 반환 */
static uint16_t parse_n(const char *s)
{
    uint16_t v = 0;
    uint8_t  len = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || ++len > 3) return 0;
        v = (uint16_t)(v * 10 + (uint16_t)(*s - '0'));
    }
    return v;                             /* "" 또는 "0" → 0 = 오류 */
}

static const char *state_name(uint8_t s)
{
    switch (s) {
    case ST_LOCKED:  return "LOCKED";
    case ST_OPENING: return "OPENING";
    case ST_OPEN:    return "OPEN";
    case ST_CLOSING: return "CLOSING";
    case ST_LOCKOUT: return "LOCKOUT";
    default:         return "?";
    }
}

static const char *method_name(uint8_t m)
{
    switch (m) {
    case METHOD_PIN: return "PIN";
    case METHOD_FP:  return "FP";
    case METHOD_BT:  return "BT";
    default:         return "?";
    }
}

static const char *result_name(uint8_t r)
{
    switch (r) {
    case LOG_OK:     return "OK";
    case LOG_FAIL:   return "FAIL";
    case LOG_DENIED: return "DENY";
    default:         return "?";
    }
}

/* PIN 틀림 처리 (모든 PIN 명령 공통)
 *  - LOCKED: door_report_fail()이 키패드와 같은 auth_fail()을 불러서
 *            실패 횟수 +1, 기록(?, BT, FAIL), LCD "Wrong! n/5", 5회면 LOCKOUT
 *  - 그 외(문 열림 등): door_report_fail()은 아무것도 안 하므로 기록만 직접 남김 */
static void pin_wrong(void)
{
    if (door_state() == (uint8_t)ST_LOCKED) door_report_fail(METHOD_BT);
    else                                     log_add(0xFF, METHOD_BT, LOG_FAIL);
    tx_line("ERR,PIN");
}

/* $LOG, $TIME, $HOURS용 관리자 확인. 통과하면 1, 아니면 오류 응답까지 보내고 0
 *  LOCKOUT 중에는 PIN을 아예 확인하지 않음 (키패드도 잠금 중엔 입력을 무시) */
static uint8_t admin_ok(const char *pin)
{
    int8_t  id;
    uint8_t role = ROLE_USER;

    if (door_state() == (uint8_t)ST_LOCKOUT) { tx_line("ERR,LOCKOUT"); return 0; }

    id = pin_check(pin);                  /* 맞으면 user_id(0~15), 틀리면 AUTH_FAIL */
    if (id < 0) { pin_wrong(); return 0; }

    if (!user_get((uint8_t)id, 0, &role) || role != ROLE_ADMIN) {
        tx_line("ERR,AUTH");              /* 일반 사용자 PIN: 실패 횟수엔 안 넣음 */
        return 0;
    }
    return 1;
}

/* ===========================================================================
 *  6. 명령 처리
 * ========================================================================= */

/* $OPEN,<PIN> */
static void cmd_open(char *f[], uint8_t n)
{
    int8_t  id;
    uint8_t st, role = ROLE_USER;

    if (n != 2) { tx_line("ERR,FMT"); return; }

    /* ① 문 상태 먼저: LOCKED일 때만 원격 열기 허용 */
    st = door_state();
    if (st == (uint8_t)ST_LOCKOUT) { tx_line("ERR,LOCKOUT"); return; }
    if (st != (uint8_t)ST_LOCKED)  { tx_line("ERR,BUSY");    return; }

    /* ② PIN 확인. 틀리면 실패 횟수 +1 & 기록(BT, FAIL) */
    id = pin_check(f[1]);
    if (id < 0) { pin_wrong(); return; }

    /* ③ 관리자만 원격 열기 가능. 일반 사용자는 기록(그 id, BT, DENY)만, 횟수 X */
    if (!user_get((uint8_t)id, 0, &role) || role != ROLE_ADMIN) {
        log_add((uint8_t)id, METHOD_BT, LOG_DENIED);
        tx_line("ERR,AUTH");
        return;
    }

    /* ④ 열기: door.c의 auth_success()를 그대로 거침
     *    → 실패 횟수·잠금 단계 0, 기록(id, BT, OK), 서보 열림, LCD "Welcome! ID n" */
    if (door_remote_open((uint8_t)id)) tx_line("OK");
    else                               tx_line("ERR,BUSY");   /* 이론상 안 옴 (②~④ 사이 상태 안 바뀜) */
}

/* $STATUS → ST,LOCKED,0,12/08 19:15 */
static void cmd_status(uint8_t n)
{
    RtcTime t;
    char    tm[16];                       /* "MM/DD hh:mm?" */
    char    r[REPLY_MAX];

    if (n != 1) { tx_line("ERR,FMT"); return; }

    if (rtc_read(&t)) {                   /* I2C 약 1ms */
        rtc_fmt(&t, tm);                  /* "12/08 19:15:30" */
        tm[11] = '\0';                    /* 초 잘라서 "12/08 19:15" */
        if (!rtc_valid()) strcat(tm, "?"); /* 시각 안 맞춘 상태 표시 */
    } else {
        strcpy(tm, "--/-- --:--");        /* RTC 응답 없음 */
    }

    snprintf(r, sizeof r, "ST,%s,%u,%s",
             state_name(door_state()), (unsigned)door_fail_count(), tm);
    tx_line(r);
}

/* $LOG,<N>,<PIN> — 여기선 준비만 하고, 실제 전송은 log_step()이 나눠서 */
static void cmd_log(char *f[], uint8_t n)
{
    uint16_t want;

    if (n != 3) { tx_line("ERR,FMT"); return; }
    want = parse_n(f[1]);
    if (want == 0 || want > LOG_N_MAX) { tx_line("ERR,FMT"); return; }
    if (!admin_ok(f[2])) return;

    if (want > log_count()) want = log_count();   /* 저장된 것보다 많이 달라면 있는 만큼 */
    log_idx  = 0;
    log_left = want;
    if (want == 0) tx_line("END");                /* 기록이 하나도 없음 */
}

/* 기록 전송: tx 버퍼에 한 줄 들어갈 자리가 있는 동안만 넣고 리턴 */
static void log_step(void)
{
    LogEntry e;
    RtcTime  t;
    char     ts[15], id[4], r[REPLY_MAX];

    while (log_left && tx_free() >= REPLY_MAX) {
        if (log_read(log_idx, &e)) {      /* EEPROM에서 8바이트 읽기 (쓰는 중이면 끝날 때까지 잠깐 대기) */
            if (e.time) { rtc_unpack(e.time, &t); rtc_fmt(&t, ts); }
            else        rtc_fmt(0, ts);   /* 기록 당시 시각 모름 → "--/-- --:--:--" */

            if (e.user_id == 0xFF) strcpy(id, "?");
            else snprintf(id, sizeof id, "%u", (unsigned)e.user_id);

            snprintf(r, sizeof r, "L,%u,%s,%s,%s,%s",
                     (unsigned)(log_idx + 1), ts, id,
                     method_name(e.method), result_name(e.result));
            tx_line(r);                   /* 예) L,1,12/08 19:15:30,0,BT,OK */
        }
        log_idx++;
        log_left--;
        if (!log_left) tx_line("END");    /* END는 짧아서 남은 자리에 항상 들어감 */
    }
}

/* $TIME,<YYMMDDhhmm[ss]>,<PIN> */
static void cmd_time(char *f[], uint8_t n)
{
    RtcTime t;
    uint8_t len;
    const char *s;

    if (n != 3) { tx_line("ERR,FMT"); return; }

    /* ① 형식 검사 먼저 (PIN 확인 전) → 오타로 실패 횟수가 늘지 않게 */
    s = f[1];
    len = (uint8_t)strlen(s);
    if (len != 10 && len != 12) { tx_line("ERR,FMT"); return; }
    t.sec = 0;
    if (!dig2(s, &t.year) || !dig2(s + 2, &t.month) || !dig2(s + 4, &t.day) ||
        !dig2(s + 6, &t.hour) || !dig2(s + 8, &t.min) ||
        (len == 12 && !dig2(s + 10, &t.sec))) {
        tx_line("ERR,FMT");
        return;
    }
    t.wday = 0;                           /* rtc_set()이 날짜로 계산해서 넣음 */

    /* ② 관리자 확인 */
    if (!admin_ok(f[2])) return;

    /* ③ 설정. 날짜 유효성(2/30, 13월 등)은 rtc_set 안에서 검사 */
    if (!rtc_set(&t)) { tx_line("ERR,TIME"); return; }
    tx_line("OK");
}

/* $HOURS,<id>,<PIN> / $HOURS,<id>,ANY,<PIN> / $HOURS,<id>,<SS>,<EE>,<PIN> */
static void cmd_hours(char *f[], uint8_t n)
{
    User    u;
    uint8_t id, s = HOUR_ANY, e = 0;
    char    r[REPLY_MAX];

    /* ① 형식 검사 먼저 (PIN 확인 전) → 오타로 실패 횟수가 늘지 않게 */
    if (n < 3 || n > 5 || !num2(f[1], &id) || id >= USER_MAX) { tx_line("ERR,FMT"); return; }
    if (n == 4 && strcmp(f[2], "ANY") && strcmp(f[2], "any")) { tx_line("ERR,FMT"); return; }
    if (n == 5 && (!num2(f[2], &s) || !num2(f[3], &e) || s > 23 || e > 23 || s == e)) {
        tx_line("ERR,FMT");               /* SS == EE면 한 시간도 안 열리므로 막음 */
        return;
    }

    /* ② 관리자 확인 (PIN은 항상 마지막 필드) */
    if (!admin_ok(f[n - 1])) return;

    /* ③ 대상 사용자 */
    if (!user_read(id, &u)) { tx_line("ERR,USER"); return; }

    if (n > 3) {                          /* 설정 / 해제 */
        if (u.role == ROLE_ADMIN) { tx_line("ERR,ADMIN"); return; }
        u.start_hour = s;                 /* ANY면 HOUR_ANY, 0 (처음 만들 때와 같은 값) */
        u.end_hour   = e;
        if (user_write(id, &u) != STORE_OK) { tx_line("ERR,SAVE"); return; }
    }

    /* ④ 응답: 지금 저장된 값 */
    if (u.role == ROLE_ADMIN)
        snprintf(r, sizeof r, "HOURS,%u,ADMIN", (unsigned)id);
    else if (u.start_hour == HOUR_ANY)
        snprintf(r, sizeof r, "%sHOURS,%u,ANY", (n > 3) ? "OK," : "", (unsigned)id);
    else
        snprintf(r, sizeof r, "%sHOURS,%u,%02u,%02u", (n > 3) ? "OK," : "",
                 (unsigned)id, (unsigned)u.start_hour, (unsigned)u.end_hour);
    tx_line(r);
}

/* 완성된 한 줄을 명령별로 나눠 보냄 */
static void handle(char *s)
{
    char   *f[6];
    uint8_t n = split(s, f, 6);           /* 필드는 최대 5개($HOURS 설정), 6개째가 생기면 형식 오류 */

    if      (!strcmp(f[0], "$OPEN"))   cmd_open(f, n);
    else if (!strcmp(f[0], "$STATUS")) cmd_status(n);
    else if (!strcmp(f[0], "$LOG"))    cmd_log(f, n);
    else if (!strcmp(f[0], "$TIME"))   cmd_time(f, n);
    else if (!strcmp(f[0], "$HOURS"))  cmd_hours(f, n);
    else                               tx_line("ERR,CMD");
}

/* ===========================================================================
 *  7. 메인 루프에서 매번 호출 (iface.h)
 * ========================================================================= */
void bt_task(void)
{
    char c;

    if (!inited) bt_init();

    /* $LOG 전송 중이면 그것만. 새로 들어온 글자는 rx 버퍼에 쌓여 있다가 끝나고 처리됨
     * (480건 × 약 32자 ≈ 16초. 그동안 rx 64바이트가 차면 넘친 글자는 버려짐) */
    if (log_left) { log_step(); return; }

    /* rx 버퍼 → line[]에 한 줄 모으기. 한 줄이 완성되면 거기서 멈춤 */
    while (!line_ready && rx_tail != rx_head) {
        c = (char)rx_buf[rx_tail];
        rx_tail = (uint8_t)((rx_tail + 1) & (RX_SIZE - 1));

        if (c == '$') {                   /* 새 명령 시작 (앞에 뭐가 있었든 버림) */
            line[0]  = '$';
            line_len = 1;
            line_on  = 1;
            line_bad = 0;
        } else if (c == '\r' || c == '\n') {
            if (line_on) {
                if (line_bad) {           /* 너무 긴 줄 */
                    if (tx_free() >= REPLY_MAX) tx_line("ERR,FMT");
                } else {
                    line[line_len] = '\0';
                    line_ready = 1;       /* 처리는 아래에서 (tx 자리 확인 후) */
                }
            }
            line_on  = 0;                 /* CR LF 둘 다 오면 두 번째는 그냥 무시됨 */
            line_len = 0;
            line_bad = 0;
        } else if (line_on) {
            if (line_len < LINE_MAX) line[line_len++] = c;
            else                     line_bad = 1;
        }
        /* '$' 전에 들어온 글자(연결 메시지·잡음)는 무시 */
    }

    /* 응답이 들어갈 자리가 있을 때만 처리 (없으면 다음 루프에서 다시) */
    if (line_ready && tx_free() >= REPLY_MAX) {
        line_ready = 0;
        handle(line);
    }
}
