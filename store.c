/* store.c — 파트 D: 저장·기록 (내장 EEPROM 4KB) + 시간대 출입 권한
 *
 * 메모리 맵과 기록 형식은 store.h 맨 위 설명 참고.
 *
 *  - 쓰기는 전부 RAM 큐 → log_task()가 EEPROM이 준비됐을 때 1바이트씩 (메인 루프 안 멈춤)
 *  - 실패 횟수·잠금 단계·epoch는 큐보다 먼저 쓴다 (전원 리셋으로 횟수 제한 우회 방지)
 *  - 이미 같은 값이 들어 있으면 안 쓰고 건너뜀 (수명·시간 절약)
 *  - 사용자 테이블은 RAM에 복사본을 두고 RAM에서 읽는다
 *  - 출입 기록은 원형 버퍼. "다음 쓸 위치"를 따로 저장하지 않고 부팅 때 순번을 훑어서 찾는다
 */
#include "config.h"
#include <stdint.h>
#include <string.h>
#include <avr/io.h>
#include <avr/eeprom.h>
#include <avr/wdt.h>
#include "iface.h"
#include "fp.h"
#include "rtc.h"
#include "store.h"

/* ---------- 메모리 맵 ---------- */
#define EE_MAGIC      0x000
#define EE_VERSION    0x001
#define EE_FAIL       0x002
#define EE_LOCK       0x003
#define EE_EPOCH      0x004
#define EE_USERS      0x010
#define USER_SIZE     9
#define LOG_BASE      0x100
#define LOG_SIZE      8

#define MAGIC         'D'
#define VERSION       3        /* 메모리 맵을 바꾸면 올리기 → 다음 부팅 때 초기화됨 (2: 사용자 9바이트, 3: 기본 사용자 변경) */

#define SEQ_RANGE     65280u   /* 순번 0 ~ 65279. 480의 배수라 한 바퀴 돌아도 칸 번호 = 순번 % 480 유지 */

_Static_assert(USER_MAX == FP_MAX_USERS, "fingerprint page = user_id");
_Static_assert(PIN_MAX_LEN <= 8, "PIN is 4-byte BCD (max 8 digits)");
_Static_assert(sizeof(User) == USER_SIZE, "User must be 9 bytes");
_Static_assert(EE_USERS + USER_MAX * USER_SIZE <= LOG_BASE, "user table overlaps log");
_Static_assert(LOG_BASE + (uint32_t)LOG_SLOTS * LOG_SIZE == (uint32_t)E2END + 1, "log must fill EEPROM");
_Static_assert(SEQ_RANGE % LOG_SLOTS == 0, "SEQ_RANGE must be a multiple of LOG_SLOTS");

#define EE_RD(a)     eeprom_read_byte((const uint8_t *)(uintptr_t)(a))
#define EE_WR(a, v)  eeprom_write_byte((uint8_t *)(uintptr_t)(a), (v))

/* 처음 쓰는 EEPROM에 넣는 기본 사용자 (stubs.c와 같음). 시연 전에 관리자 PIN 바꾸기! */
static const struct { char pin[PIN_MAX_LEN + 1]; uint8_t role; } default_users[] = {
    { "4567", ROLE_ADMIN },     /* ID 0  (VERSION 3에서 1234 → 4567) */
    { "5678", ROLE_USER  },     /* ID 1 */
    { "6789", ROLE_USER  },     /* ID 2  (VERSION 3에서 추가: 센서에 등록된 지문 2번과 짝) */
};
#define DEFAULT_USER_N (sizeof default_users / sizeof default_users[0])

/* ---------- RAM 상태 ---------- */
static User     users[USER_MAX];
static uint8_t  fail_cnt, lock_lvl, epoch;

#define P_FAIL   0x01             /* 우선 쓰기 표시 */
#define P_LOCK   0x02
#define P_EPOCH  0x04
static uint8_t  prio;

#define Q_SIZE   64               /* 2의 거듭제곱. 실제로 63개까지 */
static uint16_t q_addr[Q_SIZE];
static uint8_t  q_val[Q_SIZE];
static uint8_t  q_head, q_tail;

static uint16_t log_next;         /* 다음 기록의 순번 */
static uint16_t log_n;            /* 최신부터 끊김 없이 이어진 기록 수 */
static uint16_t scrub_slot;       /* 옛 기록 정리 위치 (LOG_SLOTS면 끝) */

/* =====================================================
 * 1. EEPROM 쓰기 큐
 * ===================================================== */
static uint8_t q_used(void) { return (uint8_t)((q_head - q_tail) & (Q_SIZE - 1)); }

/* 할 일이 없을 때만: 초기화 전의 옛 기록(epoch가 다른 칸)을 하나씩 완전히 무효로 만든다.
 * epoch는 4비트라 16번 초기화하면 같은 값이 돌아오는데, 그때 옛 기록이 되살아나지 않게 */
static void scrub_step(void)
{
    uint16_t a;
    if (scrub_slot >= LOG_SLOTS) return;
    a = (uint16_t)(LOG_BASE + scrub_slot * LOG_SIZE);
    scrub_slot++;
    if (EE_RD(a + 7) != 0xFF && (EE_RD(a + 5) >> 4) != epoch)
        EE_WR(a + 7, 0xFF);
}

/* EEPROM이 준비됐을 때만 부름. 다음 쓸 것 하나를 쓰고 바로 리턴 (기다리지 않음) */
static void ee_step(void)
{
    uint8_t  n, v;
    uint16_t a;

    for (n = 0; n < 8; n++) {                 /* 같은 값이라 건너뛰는 건 한 번에 8개까지 */
        if (prio & P_FAIL)       { prio &= (uint8_t)~P_FAIL;  a = EE_FAIL;  v = fail_cnt; }
        else if (prio & P_LOCK)  { prio &= (uint8_t)~P_LOCK;  a = EE_LOCK;  v = lock_lvl; }
        else if (prio & P_EPOCH) { prio &= (uint8_t)~P_EPOCH; a = EE_EPOCH; v = epoch; }
        else if (q_tail != q_head) {
            a = q_addr[q_tail];
            v = q_val[q_tail];
            q_tail = (uint8_t)((q_tail + 1) & (Q_SIZE - 1));
        } else {
            scrub_step();
            return;
        }
        if (EE_RD(a) != v) {                  /* 준비된 상태라 읽기는 즉시 */
            EE_WR(a, v);                      /* 쓰기 시작만 하고 리턴 (약 8.5ms 걸림) */
            return;
        }
    }
}

static void q_push(uint16_t a, uint8_t v)
{
    uint8_t next = (uint8_t)((q_head + 1) & (Q_SIZE - 1));
    while (next == q_tail) {                  /* 큐가 꽉 참 (거의 없음) → 기다려서 하나 비우기 */
        eeprom_busy_wait();
        wdt_reset();
        ee_step();
    }
    q_addr[q_head] = a;
    q_val[q_head]  = v;
    q_head = next;
}

/* 아직 큐에 있는 값까지 반영해서 읽기 (기록 보기용) */
static uint8_t ee_read(uint16_t a)
{
    uint8_t i = q_head;
    while (i != q_tail) {                     /* 최신 것부터 */
        i = (uint8_t)((i - 1) & (Q_SIZE - 1));
        if (q_addr[i] == a) return q_val[i];
    }
    eeprom_busy_wait();
    return EE_RD(a);
}

void log_task(void)
{
    if (!eeprom_is_ready()) return;           /* 아직 이전 바이트 쓰는 중 */
    ee_step();
}

uint8_t store_pending(void)
{
    uint8_t n = q_used();
    if (prio & P_FAIL)  n++;
    if (prio & P_LOCK)  n++;
    if (prio & P_EPOCH) n++;
    if (!eeprom_is_ready()) n++;
    return n;
}

/* =====================================================
 * 2. 사용자 테이블
 * ===================================================== */
uint8_t pin_encode(const char *pin, uint8_t out[4])
{
    uint8_t n, d;
    memset(out, 0xFF, 4);
    for (n = 0; pin[n]; n++) {
        if (n >= PIN_MAX_LEN || pin[n] < '0' || pin[n] > '9') return 0;
        d = (uint8_t)(pin[n] - '0');
        if (n & 1) out[n >> 1] = (uint8_t)((out[n >> 1] & 0xF0) | d);
        else       out[n >> 1] = (uint8_t)((d << 4) | 0x0F);
    }
    return n >= PIN_MIN_LEN;
}

/* BCD PIN이 올바른지: 숫자 PIN_MIN_LEN~PIN_MAX_LEN개 + 뒤는 전부 0xF */
static uint8_t pin_bcd_ok(const uint8_t p[4])
{
    uint8_t i, d, n = 0, end = 0;
    for (i = 0; i < 8; i++) {
        d = (i & 1) ? (uint8_t)(p[i >> 1] & 0x0F) : (uint8_t)(p[i >> 1] >> 4);
        if (d == 0x0F)        end = 1;
        else if (d > 9 || end) return 0;
        else                   n++;
    }
    return n >= PIN_MIN_LEN && n <= PIN_MAX_LEN;
}

static uint8_t admin_count(void)
{
    uint8_t i, n = 0;
    for (i = 0; i < USER_MAX; i++)
        if (users[i].valid == USER_VALID && users[i].role == ROLE_ADMIN) n++;
    return n;
}

/* RAM의 사용자 1명을 EEPROM 큐로. valid는 마지막: 쓰다 꺼지면 새 사용자는 안 생긴 걸로 */
static void user_save(uint8_t id)
{
    const uint8_t *p = (const uint8_t *)&users[id];
    uint16_t a = (uint16_t)(EE_USERS + id * USER_SIZE);
    uint8_t j;
    for (j = 1; j < USER_SIZE; j++) q_push((uint16_t)(a + j), p[j]);
    q_push(a, p[0]);
}

uint8_t user_read(uint8_t id, User *u)
{
    if (id >= USER_MAX || users[id].valid != USER_VALID) return 0;
    *u = users[id];
    return 1;
}

int8_t user_write(uint8_t id, const User *u)
{
    uint8_t i;
    if (id >= USER_MAX || u->valid != USER_VALID) return STORE_E_RANGE;
    if (u->role > ROLE_ADMIN) return STORE_E_RANGE;
    if (u->start_hour != HOUR_ANY && (u->start_hour > 23 || u->end_hour > 23)) return STORE_E_RANGE;
    if (u->fp_id != FP_NONE && u->fp_id >= USER_MAX) return STORE_E_RANGE;
    if (!pin_bcd_ok(u->pin)) return STORE_E_PIN;
    for (i = 0; i < USER_MAX; i++)
        if (i != id && users[i].valid == USER_VALID && memcmp(users[i].pin, u->pin, 4) == 0)
            return STORE_E_DUP;               /* PIN이 같으면 누군지 구분 못 함 */
    if (u->role != ROLE_ADMIN && users[id].valid == USER_VALID &&
        users[id].role == ROLE_ADMIN && admin_count() <= 1)
        return STORE_E_ADMIN;                 /* 관리자가 없으면 관리자 메뉴에 못 들어감 */

    users[id] = *u;
    user_save(id);
    return STORE_OK;
}

int8_t user_add(const char *pin, uint8_t role)
{
    User u;
    int8_t r;
    uint8_t i;

    for (i = 0; i < USER_MAX && users[i].valid == USER_VALID; i++) { }
    if (i >= USER_MAX) return STORE_E_FULL;
    if (!pin_encode(pin, u.pin)) return STORE_E_PIN;
    u.valid      = USER_VALID;
    u.role       = role;
    u.fp_id      = FP_NONE;
    u.start_hour = HOUR_ANY;
    u.end_hour   = 0;
    r = user_write(i, &u);
    return (r == STORE_OK) ? (int8_t)i : r;
}

int8_t user_delete(uint8_t id)
{
    if (id >= USER_MAX) return STORE_E_RANGE;
    if (users[id].valid != USER_VALID) return STORE_E_EMPTY;
    if (users[id].role == ROLE_ADMIN && admin_count() <= 1) return STORE_E_ADMIN;
    users[id].valid = 0xFF;
    q_push((uint16_t)(EE_USERS + id * USER_SIZE), 0xFF);
    return STORE_OK;
}

uint8_t user_count(void)
{
    uint8_t i, n = 0;
    for (i = 0; i < USER_MAX; i++)
        if (users[i].valid == USER_VALID) n++;
    return n;
}

/* ---- iface.h ---- */
int8_t pin_check(const char *pin)
{
    uint8_t p[4], i;
    if (!pin_encode(pin, p)) return AUTH_FAIL;
    for (i = 0; i < USER_MAX; i++)
        if (users[i].valid == USER_VALID && memcmp(users[i].pin, p, 4) == 0)
            return (int8_t)i;
    return AUTH_FAIL;
}

uint8_t user_get(uint8_t id, uint8_t *angle, uint8_t *role)
{
    if (id >= USER_MAX || users[id].valid != USER_VALID) return 0;
    if (angle) *angle = DOOR_OPEN_DEG;      /* 모든 사용자 같은 각도 */
    if (role)  *role  = users[id].role;
    return 1;
}

/* =====================================================
 * 3. 시간대 출입 권한
 * ===================================================== */
uint8_t in_window(uint8_t now, uint8_t s, uint8_t e)
{
    if (s == HOUR_ANY) return 1;              /* 제한 없음 */
    if (s <= e) return (now >= s && now < e); /* 예: 9~18시 */
    return (now >= s || now < e);             /* 자정을 넘는 구간, 예: 22~6시 */
}

uint8_t access_allowed(uint8_t id)
{
    RtcTime t;
    const User *u;

    if (id >= USER_MAX || users[id].valid != USER_VALID) return 0;
    u = &users[id];
    if (u->role == ROLE_ADMIN || u->start_hour == HOUR_ANY) return 1;
    if (!rtc_read(&t) || !rtc_valid()) return RTC_FAIL_ALLOW;   /* 시각을 모름 */
    return in_window(t.hour, u->start_hour, u->end_hour);
}

/* =====================================================
 * 4. 실패 횟수·잠금 단계
 * ===================================================== */
void fail_load(uint8_t *count, uint8_t *level)
{
    *count = fail_cnt;
    *level = lock_lvl;
}

void fail_save(uint8_t count, uint8_t level)
{
    if (count != fail_cnt) { fail_cnt = count; prio |= P_FAIL; }
    if (level != lock_lvl) { lock_lvl = level; prio |= P_LOCK; }
}

/* =====================================================
 * 5. 출입 기록 (원형 버퍼)
 * ===================================================== */
static uint16_t slot_addr(uint16_t slot) { return (uint16_t)(LOG_BASE + slot * LOG_SIZE); }

static uint16_t seq_next(uint16_t s) { return (s + 1u >= SEQ_RANGE) ? 0 : (uint16_t)(s + 1); }

static uint16_t seq_sub(uint16_t s, uint16_t k)          /* (s - k) mod SEQ_RANGE, k ≤ 480 */
{
    return (s >= k) ? (uint16_t)(s - k) : (uint16_t)(s + (SEQ_RANGE - k));
}

static uint8_t seq_after(uint16_t a, uint16_t b)         /* a가 b보다 나중 순번이면 1 */
{
    uint16_t d = (a >= b) ? (uint16_t)(a - b) : (uint16_t)(a + (SEQ_RANGE - b));
    return d != 0 && d < SEQ_RANGE / 2;
}

/* 부팅 때 EEPROM에서 직접 읽음. 지금 epoch의 온전한 기록이면 순번을 돌려줌 */
static uint8_t slot_seq(uint16_t slot, uint16_t *seq)
{
    uint16_t a = slot_addr(slot);
    uint16_t s = (uint16_t)(EE_RD(a + 6) | ((uint16_t)EE_RD(a + 7) << 8));
    if (s >= SEQ_RANGE || s % LOG_SLOTS != slot) return 0;  /* 0xFFxx = 비었거나 쓰다 끊김 */
    if ((EE_RD(a + 5) >> 4) != epoch) return 0;              /* 초기화 전 기록 */
    *seq = s;
    return 1;
}

/* 최신 기록 = "다음 칸이 이어지는 순번이 아닌" 칸 중 가장 나중 순번 */
static void log_scan(void)
{
    uint16_t k, s, s2, best = 0, want;
    uint8_t  found = 0;

    log_n = 0;
    log_next = 0;
    for (k = 0; k < LOG_SLOTS; k++) {
        if (!slot_seq(k, &s)) continue;
        if (slot_seq((uint16_t)((k + 1) % LOG_SLOTS), &s2) && s2 == seq_next(s)) continue;
        if (!found || seq_after(s, best)) { best = s; found = 1; }
    }
    if (!found) return;

    log_next = seq_next(best);
    log_n = 1;
    while (log_n < LOG_SLOTS) {              /* 최신에서 거꾸로, 순번이 이어지는 동안 */
        want = seq_sub(best, log_n);
        if (!slot_seq((uint16_t)(want % LOG_SLOTS), &s) || s != want) break;
        log_n++;
    }
}

void log_add(uint8_t user_id, uint8_t method, uint8_t ok)
{
    RtcTime  t;
    uint32_t tm = 0;
    uint16_t a  = slot_addr((uint16_t)(log_next % LOG_SLOTS));
    uint8_t  mr = (uint8_t)((method & 0x03) | ((ok & 0x03) << 2) | (epoch << 4));

    if (rtc_read(&t) && rtc_valid()) tm = rtc_pack(&t);

    q_push((uint16_t)(a + 7), 0xFF);          /* ① 이 칸을 먼저 무효로 → 쓰다 꺼지면 무시됨 */
    q_push((uint16_t)(a + 0), (uint8_t)tm);   /* ② 내용 */
    q_push((uint16_t)(a + 1), (uint8_t)(tm >> 8));
    q_push((uint16_t)(a + 2), (uint8_t)(tm >> 16));
    q_push((uint16_t)(a + 3), (uint8_t)(tm >> 24));
    q_push((uint16_t)(a + 4), user_id);
    q_push((uint16_t)(a + 5), mr);
    q_push((uint16_t)(a + 6), (uint8_t)log_next);         /* ③ 순번은 맨 마지막 */
    q_push((uint16_t)(a + 7), (uint8_t)(log_next >> 8));

    log_next = seq_next(log_next);
    if (log_n < LOG_SLOTS) log_n++;
}

uint16_t log_count(void) { return log_n; }

uint8_t log_read(uint16_t idx, LogEntry *e)
{
    uint16_t seq, a;
    uint8_t  mr;

    if (idx >= log_n) return 0;
    seq = seq_sub(log_next, (uint16_t)(idx + 1));
    a = slot_addr((uint16_t)(seq % LOG_SLOTS));
    e->time = (uint32_t)ee_read(a) | ((uint32_t)ee_read((uint16_t)(a + 1)) << 8) |
              ((uint32_t)ee_read((uint16_t)(a + 2)) << 16) | ((uint32_t)ee_read((uint16_t)(a + 3)) << 24);
    e->user_id = ee_read((uint16_t)(a + 4));
    mr = ee_read((uint16_t)(a + 5));
    e->method = mr & 0x03;
    e->result = (mr >> 2) & 0x03;
    e->seq = seq;
    return 1;
}

/* =====================================================
 * 6. 초기화
 * ===================================================== */
static void format(void)
{
    uint8_t i;

    epoch = (uint8_t)((EE_RD(EE_EPOCH) + 1) & 0x0F);   /* 옛 기록이 남아 있어도 무효가 되게 */
    fail_cnt = 0;
    lock_lvl = 0;
    prio = P_FAIL | P_LOCK | P_EPOCH;

    for (i = 0; i < USER_MAX; i++) {
        memset(&users[i], 0xFF, sizeof(User));
        if (i < DEFAULT_USER_N) {
            pin_encode(default_users[i].pin, users[i].pin);
            users[i].valid      = USER_VALID;
            users[i].role       = default_users[i].role;
            users[i].fp_id      = FP_NONE;
            users[i].start_hour = HOUR_ANY;
            users[i].end_hour   = 0;
            user_save(i);
        } else {
            q_push((uint16_t)(EE_USERS + i * USER_SIZE), 0xFF);   /* 빈 칸 */
        }
    }
    q_push(EE_VERSION, VERSION);              /* 매직은 맨 마지막: 도중에 꺼지면 다음 부팅에 다시 초기화 */
    q_push(EE_MAGIC, MAGIC);
}

static void load(void)
{
    uint8_t i, j;
    uint8_t *p;

    epoch    = (uint8_t)(EE_RD(EE_EPOCH) & 0x0F);
    fail_cnt = EE_RD(EE_FAIL);
    lock_lvl = EE_RD(EE_LOCK);
    if (fail_cnt > FAIL_LIMIT) {              /* 정상이면 넘을 수 없는 값 = 깨짐 → 잠금 쪽으로 */
        fail_cnt = FAIL_LIMIT;
        if (lock_lvl == 0) lock_lvl = 1;
        prio |= P_FAIL | P_LOCK;
    }

    for (i = 0; i < USER_MAX; i++) {
        p = (uint8_t *)&users[i];
        for (j = 0; j < USER_SIZE; j++)
            p[j] = EE_RD(EE_USERS + i * USER_SIZE + j);
        if (users[i].role > ROLE_ADMIN) users[i].role = ROLE_USER;
    }
}

void store_init(void)
{
    q_head = q_tail = 0;
    prio = 0;
    scrub_slot = LOG_SLOTS;

    rtc_init();
    if (EE_RD(EE_MAGIC) != MAGIC || EE_RD(EE_VERSION) != VERSION) format();
    else                                                         load();
    log_scan();
    scrub_slot = 0;                           /* 부팅마다 한 바퀴 정리 (한가할 때만) */
}
