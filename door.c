/* door.c — 메인 상태머신 + 비밀번호 입력 + 실패 잠금 + 화면 내용
 *
 *  LOCKED --인증 성공--> OPENING --도착--> OPEN --N초--> CLOSING --도착--> LOCKED
 *  LOCKED --실패 5회--> LOCKOUT --시간 끝--> LOCKED
 *
 *  - 지문 실패와 비밀번호 실패는 같은 횟수에 더함
 *  - LOCKOUT에서는 모든 입력 무시
 *  - 잠금 시간 30s → 60s → 120s, 인증 성공하면 0으로 초기화
 *  - 실패 횟수는 fail_save()로 EEPROM 저장 → 전원 껐다 켜도 잠금 유지 */
#include "config.h"
#include <stdio.h>
#include <string.h>
#include "tick.h"
#include "keypad.h"
#include "servo.h"
#include "lcd.h"
#include "led.h"
#include "iface.h"
#include "door.h"
#include "fp.h"
#include "rtc.h"
#include "store.h"

#define BOOT_MSG_MS   3000      /* 부팅 후 이 시간 동안 RTC 상태 표시 */
#define CLOCK_RD_MS   250       /* 화면 시계용 RTC 읽기 간격 (1초보다 짧아야 초가 안 건너뜀) */

/* ---- 키패드 관리자 메뉴 (LOCKED 상태 안에서만) ----
 *  A → 관리자 PIN → 시각 설정: YYMMDDhhmm 또는 YYMMDDhhmmss 입력 후 #
 *  B → 관리자 PIN → 기록 보기: # 또는 B = 이전(더 오래된) 기록, A = 다음(최근) 기록
 *  C → 관리자 PIN → 사용자 출입 시간: IISSEE 6자리 후 #  (II = 사용자 번호, SS시부터 EE시 전까지)
 *        010918# → ID1은 09:00~17:59만     012206# → ID1은 22:00~05:59만 (자정 넘김)
 *        019900# → ID1 제한 없음 (SS = 99) 저장 후에도 메뉴에 남아 있어서 다른 사용자도 이어서 설정 가능
 *        번호 2자리를 누르면 윗줄에 그 사용자의 지금 설정이 보임
 *  * = 한 글자 지우기 (비어 있으면 나가기), D = 바로 나가기, 30초 동안 입력 없으면 자동으로 나감
 *  메뉴에 있는 동안 지문 인증 결과는 무시 (문 안 열림) */
#define MENU_NONE        0
#define MENU_PIN         1      /* 관리자 PIN 입력 중 */
#define MENU_LOG         2
#define MENU_TIME        3
#define MENU_HOURS       4
#define HOURS_ANY_KEY    99     /* SS 자리에 99 = 시간 제한 없음 */
#define MENU_TIMEOUT_MS  30000UL

static const uint32_t lockout_ms[3] = { 30000UL, 60000UL, 120000UL };

static DoorState state = ST_LOCKED;
static uint32_t  state_t0 = 0;        /* 현재 상태에 들어간 시각 */

static uint8_t   fail_count = 0;
static uint8_t   lock_level = 0;      /* 지금까지 잠긴 횟수 (다음 잠금 시간 결정) */
static uint32_t  lock_dur = 0;

static char      pin_buf[PIN_MAX_LEN + 1];
static uint8_t   pin_len = 0;

static int8_t    cur_user = -1;
static uint8_t   cur_angle = 90;

static char      msg[17];             /* 잠깐 띄울 안내 문구 */
static uint32_t  msg_until = 0;
static uint8_t   red_flash = 0;

static uint8_t   menu = MENU_NONE;    /* 지금 메뉴 */
static uint8_t   menu_goal;           /* PIN 확인 뒤 들어갈 메뉴 */
static char      menu_buf[13];        /* 관리자 PIN 또는 시각 숫자 */
static uint8_t   menu_len;
static uint16_t  menu_idx;            /* 기록 보기: 0 = 가장 최근 */
static char      menu_l0[17], menu_l1[17];   /* 기록 화면 (키 누를 때만 EEPROM에서 읽음) */
static uint32_t  menu_t0;             /* 마지막 키 입력 시각 */

/* ---------- 내부 함수 ---------- */

static void set_state(DoorState s)
{
    state = s;
    state_t0 = millis();
}

static void show_msg(const char *s)
{
    snprintf(msg, sizeof msg, "%s", s);
    msg_until = millis() + MSG_SHOW_MS;
}

static void pin_clear(void)
{
    pin_len = 0;
    pin_buf[0] = '\0';
}

static void enter_lockout(void)
{
    uint8_t idx = (lock_level > 2) ? 2 : lock_level;
    lock_dur = lockout_ms[idx];
    if (lock_level < 255) lock_level++;
    fail_save(fail_count, lock_level);
    pin_clear();
    red_flash = 0;
    set_state(ST_LOCKOUT);
}

static void auth_fail(uint8_t method);

static void auth_success(int8_t user_id, uint8_t method)
{
    uint8_t angle = 90, role = 0;
    if (!user_get((uint8_t)user_id, &angle, &role)) {   /* 지워진 사용자의 지문 → 실패로 */
        auth_fail(method);
        return;
    }
    if (!access_allowed((uint8_t)user_id)) {             /* 출입 가능 시간이 아님 */
        log_add((uint8_t)user_id, method, LOG_DENIED);   /* 실패 횟수에는 안 넣음 */
        pin_clear();
        show_msg("Not allowed now");
        red_flash = 1;
        return;
    }

    fail_count = 0;
    lock_level = 0;
    fail_save(fail_count, lock_level);
    log_add((uint8_t)user_id, method, LOG_OK);

    cur_user  = user_id;
    cur_angle = angle;
    pin_clear();
    msg_until = 0;
    servo_set_target(cur_angle);
    set_state(ST_OPENING);
}

static void auth_fail(uint8_t method)
{
    char s[17];
    if (fail_count < 255) fail_count++;
    log_add(0xFF, method, LOG_FAIL);      /* 0xFF = 알 수 없는 사용자 */
    pin_clear();

    if (fail_count >= FAIL_LIMIT) {
        enter_lockout();
    } else {
        fail_save(fail_count, lock_level);
        snprintf(s, sizeof s, "Wrong! %u/%u", fail_count, FAIL_LIMIT);
        show_msg(s);
        red_flash = 1;
    }
}

/* ---------- 키패드 관리자 메뉴 ---------- */

static void menu_exit(void)
{
    menu = MENU_NONE;
    menu_len = 0;
    menu_buf[0] = '\0';
}

static void menu_start(uint8_t goal)
{
    pin_clear();
    msg_until = 0;
    menu_goal = goal;
    menu_len = 0;
    menu_buf[0] = '\0';
    menu = MENU_PIN;
    menu_t0 = millis();
}

static const char *method_short(uint8_t m)
{
    switch (m) {
    case METHOD_PIN: return "PIN";
    case METHOD_FP:  return "FP";
    case METHOD_BT:  return "BT";
    default:         return "?";
    }
}

static const char *result_short(uint8_t r)
{
    switch (r) {
    case LOG_OK:     return "OK";
    case LOG_FAIL:   return "FAIL";
    case LOG_DENIED: return "DENY";
    default:         return "?";
    }
}

/* menu_idx번 기록을 화면 두 줄로:  "12/01 17:14:05"  /  "1:U0 FP OK" */
static void log_load(void)
{
    LogEntry e;
    RtcTime  t;
    char     ts[15], uid[4];

    if (!log_read(menu_idx, &e)) {
        snprintf(menu_l0, sizeof menu_l0, "No log");
        menu_l1[0] = '\0';
        return;
    }
    if (e.time) { rtc_unpack(e.time, &t); rtc_fmt(&t, ts); }
    else        rtc_fmt(0, ts);                      /* 시각 모름 */
    if (e.user_id == 0xFF) snprintf(uid, sizeof uid, "?");
    else                   snprintf(uid, sizeof uid, "%u", (unsigned)e.user_id);
    snprintf(menu_l0, sizeof menu_l0, "%s", ts);
    snprintf(menu_l1, sizeof menu_l1, "%u:U%s %s %s", (unsigned)(menu_idx + 1), uid,
             method_short(e.method), result_short(e.result));
}

static uint8_t d2(const char *s) { return (uint8_t)((s[0] - '0') * 10 + (s[1] - '0')); }

static void time_confirm(void)
{
    RtcTime t;
    if (menu_len != 10 && menu_len != 12) { show_msg("10 or 12 digits"); return; }
    t.year = d2(menu_buf);
    t.month = d2(menu_buf + 2);
    t.day  = d2(menu_buf + 4);
    t.hour = d2(menu_buf + 6);
    t.min  = d2(menu_buf + 8);
    t.sec  = (menu_len == 12) ? d2(menu_buf + 10) : 0;
    if (rtc_set(&t)) {                               /* 날짜 검사(2/30 등)도 rtc_set 안에서 */
        menu_exit();
        show_msg("Time set");
    } else {
        menu_len = 0;
        menu_buf[0] = '\0';
        show_msg("Bad time/RTC");
        red_flash = 1;
    }
}

/* 사용자 id의 출입 시간 설정을 한 줄로: "ID1 09-18"+tail, "ID1 any"+tail, "ID0 admin=any", "ID5 no user"
 * (C 메뉴 윗줄과 저장 결과 문구가 같이 씀) */
static void hours_text(char out[17], uint8_t id, const char *tail)
{
    User u;
    unsigned n = id % 100u;                          /* %u 자리 수를 컴파일러에 알려 주려고 */

    if (id >= USER_MAX || !user_read(id, &u)) snprintf(out, 17, "ID%u no user", n);
    else if (u.role == ROLE_ADMIN)            snprintf(out, 17, "ID%u admin=any", n);
    else if (u.start_hour == HOUR_ANY)        snprintf(out, 17, "ID%u any%s", n, tail);
    else snprintf(out, 17, "ID%u %02u-%02u%s", n,
                  (unsigned)(u.start_hour % 100u), (unsigned)(u.end_hour % 100u), tail);
}

/* C 메뉴: IISSEE 확인 후 저장. 저장해도 메뉴에 남음 (다른 사용자 이어서 설정) */
static void hours_confirm(void)
{
    User    u;
    uint8_t id, s, e;
    char    t[17];

    red_flash = 1;                                   /* 실패 표시 (성공이면 아래에서 끔) */
    if (menu_len != 6) { show_msg("Need 6: IISSEE"); return; }
    id = d2(menu_buf);
    s  = d2(menu_buf + 2);
    e  = d2(menu_buf + 4);
    menu_len = 0;                                    /* 성공이든 실패든 입력은 비움 */
    menu_buf[0] = '\0';

    if (id >= USER_MAX || !user_read(id, &u) || u.role == ROLE_ADMIN) {
        hours_text(t, id, "");                       /* "ID5 no user" / "ID0 admin=any" */
        show_msg(t);
        return;
    }
    if (s == HOURS_ANY_KEY) {
        s = HOUR_ANY;                                /* 처음 만들 때와 같은 값 */
        e = 0;
    } else if (s > 23 || e > 23 || s == e) {
        show_msg("Bad hours 0-23");
        return;
    }
    u.start_hour = s;
    u.end_hour   = e;
    if (user_write(id, &u) != STORE_OK) { show_msg("Save failed"); return; }

    red_flash = 0;
    hours_text(t, id, " saved");                     /* "ID1 09-18 saved" */
    show_msg(t);
}

/* C 메뉴 윗줄: 번호 2자리를 누르면 그 사용자의 지금 설정 */
static void hours_line(char out[17])
{
    if (menu_len < 2) snprintf(out, 17, "IISSEE# 99=any");
    else              hours_text(out, d2(menu_buf), " now");
}

/* C 메뉴 아랫줄: 입력한 숫자를 "ID01 09-18" 모양으로, 안 누른 자리는 _ */
static void hours_input(char out[17])
{
    static const uint8_t pos[6] = { 2, 3, 5, 6, 8, 9 };
    uint8_t i;
    strcpy(out, "ID__ __-__ #");
    for (i = 0; i < menu_len && i < 6; i++) out[pos[i]] = menu_buf[i];
}

static void menu_key(char k)
{
    uint8_t role = ROLE_USER;
    int8_t  id;

    menu_t0 = millis();
    if (k == 'D') { menu_exit(); return; }

    switch (menu) {
    case MENU_PIN:
        if (k >= '0' && k <= '9') {
            if (menu_len < PIN_MAX_LEN) { menu_buf[menu_len++] = k; menu_buf[menu_len] = '\0'; }
            msg_until = 0;
        } else if (k == '*') {
            if (menu_len) menu_buf[--menu_len] = '\0';
            else          menu_exit();
        } else if (k == '#') {
            if (menu_len < PIN_MIN_LEN) { show_msg("Too short"); break; }
            id = pin_check(menu_buf);
            menu_len = 0;
            menu_buf[0] = '\0';
            if (id < 0) {                                /* 틀린 PIN: 일반 입력과 같은 실패 횟수 */
                menu_exit();
                auth_fail(METHOD_PIN);
            } else if (!user_get((uint8_t)id, 0, &role) || role != ROLE_ADMIN) {
                menu_exit();
                show_msg("Admin only");
                red_flash = 1;
            } else {
                menu = menu_goal;
                if (menu == MENU_LOG) { menu_idx = 0; log_load(); }
            }
        }
        break;

    case MENU_LOG:
        if (k == '#' || k == 'B') {                      /* 더 오래된 기록 */
            if ((uint16_t)(menu_idx + 1) < log_count()) { menu_idx++; log_load(); }
        } else if (k == 'A') {                           /* 더 최근 기록 */
            if (menu_idx) { menu_idx--; log_load(); }
        } else if (k == '*') {
            menu_exit();
        }
        break;

    case MENU_TIME:
        if (k >= '0' && k <= '9') {
            if (menu_len < 12) { menu_buf[menu_len++] = k; menu_buf[menu_len] = '\0'; }
            msg_until = 0;
        } else if (k == '*') {
            if (menu_len) menu_buf[--menu_len] = '\0';
            else          menu_exit();
        } else if (k == '#') {
            time_confirm();
        }
        break;

    case MENU_HOURS:
        if (k >= '0' && k <= '9') {
            if (menu_len < 6) { menu_buf[menu_len++] = k; menu_buf[menu_len] = '\0'; }
            msg_until = 0;
            red_flash = 0;
        } else if (k == '*') {
            if (menu_len) menu_buf[--menu_len] = '\0';
            else          menu_exit();
        } else if (k == '#') {
            hours_confirm();
        }
        break;

    default:
        menu_exit();
        break;
    }
}

static void handle_key(char k)
{
    if (menu != MENU_NONE) { menu_key(k); return; }

    if (k >= '0' && k <= '9') {
        if (pin_len < PIN_MAX_LEN) {
            pin_buf[pin_len++] = k;
            pin_buf[pin_len] = '\0';
        }
        msg_until = 0;                    /* 입력 시작하면 안내 문구 지움 */
    } else if (k == '*') {                /* 한 글자 지우기 */
        if (pin_len) pin_buf[--pin_len] = '\0';
    } else if (k == '#') {                /* 입력 완료 */
        if (pin_len < PIN_MIN_LEN) {
            show_msg("Too short");
        } else {
            int8_t id = pin_check(pin_buf);
            if (id >= 0) auth_success(id, METHOD_PIN);
            else         auth_fail(METHOD_PIN);
        }
    } else if (k == 'A') {                /* 관리자: 시각 설정 */
        menu_start(MENU_TIME);
    } else if (k == 'B') {                /* 관리자: 기록 보기 */
        menu_start(MENU_LOG);
    } else if (k == 'C') {                /* 관리자: 사용자 출입 시간 */
        menu_start(MENU_HOURS);
    } else {
        /* 'D': 비어 있음 (파트 F) */
    }
}

/* ---------- 화면 시계 (파트 D) ---------- */

/* RTC 시각을 화면용 글자로. 시각을 안 맞춘 상태(OSF)여도 그대로 보여주고 끝에 '?' 표시
 * → 시계가 가는지, 배터리로 유지되는지 시각 설정 전에도 확인 가능 */
static void clock_line(char out[17], uint32_t now)
{
    static uint32_t last = 0;
    static uint8_t  have = 0;
    static char     cache[17];
    RtcTime t;

    if (!have || (uint32_t)(now - last) >= CLOCK_RD_MS) {
        last = now;
        have = 1;
        if (rtc_read(&t)) {
            rtc_fmt(&t, cache);                  /* "12/01 17:30:05" (14자) */
            if (!rtc_valid()) { cache[14] = ' '; cache[15] = '?'; cache[16] = '\0'; }
        } else {
            rtc_fmt(0, cache);                   /* 응답 없음 */
        }
    }
    strcpy(out, cache);
}

static const char *rtc_status_text(void)
{
    switch (rtc_status()) {
    case RTC_ST_OK:     return "RTC OK";
    case RTC_ST_NOTSET: return "RTC NOT SET";
    default:            return "RTC NONE";
    }
}

/* ---------- 공개 함수 ---------- */

void door_init(void)
{
    fail_load(&fail_count, &lock_level);
    pin_clear();
    servo_set_target(SERVO_CLOSED_DEG);

    if (fail_count >= FAIL_LIMIT && lock_level > 0) {
        /* 잠금 중에 전원이 꺼졌던 경우 → 잠금 시간을 처음부터 다시 */
        uint8_t idx = (uint8_t)((lock_level - 1 > 2) ? 2 : lock_level - 1);
        lock_dur = lockout_ms[idx];
        set_state(ST_LOCKOUT);
    } else {
        if (fail_count >= FAIL_LIMIT) fail_count = FAIL_LIMIT - 1;  /* 이상값 방어 */
        set_state(ST_LOCKED);
    }
}

void door_task(void)
{
    char k;
    int8_t fp;
    uint32_t now = millis();

    switch (state) {
    case ST_LOCKED:
        while ((k = keypad_get()) != 0) {
            handle_key(k);
            if (state != ST_LOCKED) break;
        }
        if (state != ST_LOCKED) { menu_exit(); break; }
        if (menu != MENU_NONE) {                         /* 메뉴 중: 지문 무시, 30초 무입력이면 나감 */
            (void)fp_result();
            if ((uint32_t)(now - menu_t0) >= MENU_TIMEOUT_MS) menu_exit();
            break;
        }
        fp = fp_result();
        if (fp >= 0)              auth_success(fp, METHOD_FP);
        else if (fp == AUTH_FAIL) auth_fail(METHOD_FP);
        break;

    case ST_OPENING:
        while (keypad_get()) { }          /* 열리는 중 입력은 버림 */
        (void)fp_result();
        if (servo_at_target()) set_state(ST_OPEN);
        break;

    case ST_OPEN:
        while (keypad_get()) { }
        (void)fp_result();
        if ((uint32_t)(now - state_t0) >= OPEN_HOLD_MS) {
            servo_set_target(SERVO_CLOSED_DEG);
            set_state(ST_CLOSING);
        }
        break;

    case ST_CLOSING:
        while (keypad_get()) { }
        (void)fp_result();
        if (servo_at_target()) {
            cur_user = -1;
            set_state(ST_LOCKED);
        }
        break;

    case ST_LOCKOUT:
        while (keypad_get()) { }          /* 모든 입력 무시 */
        (void)fp_result();
        if ((uint32_t)(now - state_t0) >= lock_dur) {
            fail_count = 0;               /* 잠금 단계(lock_level)는 유지 */
            fail_save(fail_count, lock_level);
            show_msg("Try again");
            set_state(ST_LOCKED);
        }
        break;
    }
}

void ui_task(void)
{
    static uint32_t last = 0;
    char l0[17], l1[17];
    uint8_t i;
    uint32_t now = millis();

    if ((uint32_t)(now - last) < 50) return;   /* 화면 내용은 50ms마다 갱신이면 충분 */
    last = now;

    switch (state) {
    case ST_LOCKED: {
        const char *prompt = fp_online() ? "Enter PIN + #"
                                         : "PIN only(FP err)";   /* 지문 센서 응답 없음 */
        if (menu != MENU_NONE) {                         /* 관리자 메뉴 */
            switch (menu) {
            case MENU_PIN:
                snprintf(l0, sizeof l0, "%s", (menu_goal == MENU_TIME)  ? "Admin PIN: Time"  :
                                              (menu_goal == MENU_HOURS) ? "Admin PIN: Hours" :
                                                                          "Admin PIN: Log");
                for (i = 0; i < menu_len; i++) l1[i] = '*';
                l1[menu_len] = '\0';
                break;
            case MENU_LOG:
                snprintf(l0, sizeof l0, "%s", menu_l0);
                snprintf(l1, sizeof l1, "%s", menu_l1);
                break;
            case MENU_HOURS:
                hours_line(l0);
                hours_input(l1);
                break;
            default:                                     /* MENU_TIME */
                snprintf(l0, sizeof l0, "YYMMDDhhmm(ss)#");
                snprintf(l1, sizeof l1, "%s", menu_buf);
                break;
            }
            if ((int32_t)(msg_until - now) > 0) snprintf(l1, sizeof l1, "%s", msg);
            else                                red_flash = 0;
        } else if ((int32_t)(msg_until - now) > 0) {     /* 안내 문구 */
            snprintf(l0, sizeof l0, "%s", prompt);
            snprintf(l1, sizeof l1, "%s", msg);
        } else if (pin_len) {                            /* 입력 중 */
            snprintf(l0, sizeof l0, "%s", prompt);
            for (i = 0; i < pin_len; i++) l1[i] = '*';   /* 비밀번호는 *로 가림 */
            l1[pin_len] = '\0';
            red_flash = 0;
        } else {                                         /* 대기: 윗줄 시계, 아랫줄 안내 */
            clock_line(l0, now);
            snprintf(l1, sizeof l1, "%s", (now < BOOT_MSG_MS) ? rtc_status_text() : prompt);
            red_flash = 0;
        }
        led_green(0);
        led_red(red_flash && ((now / 150) & 1));        /* 틀렸을 때 빨강 깜빡 */
        break;
    }

    case ST_OPENING:
    case ST_OPEN:
        snprintf(l0, sizeof l0, "Welcome! ID %d", cur_user);
        snprintf(l1, sizeof l1, "Open %u deg", servo_angle());
        led_green(1);
        led_red(0);
        break;

    case ST_CLOSING:
        snprintf(l0, sizeof l0, "Closing...");
        snprintf(l1, sizeof l1, "%u deg", servo_angle());
        led_green(0);
        led_red(0);
        break;

    case ST_LOCKOUT:
    default: {
        uint32_t left = (lock_dur - (now - state_t0) + 999) / 1000;
        if ((now - state_t0) >= lock_dur) left = 0;
        snprintf(l0, sizeof l0, "LOCKED OUT");
        snprintf(l1, sizeof l1, "Wait %lus", (unsigned long)left);
        led_green(0);
        led_red(1);
        break;
    }
    }
    lcd_line(0, l0);
    lcd_line(1, l1);
}

/* ---------- 파트 E가 쓰는 함수 ---------- */

uint8_t door_open(uint8_t angle)
{
    if (state != ST_LOCKED) return 0;
    cur_user  = -1;
    cur_angle = angle;
    servo_set_target(angle);
    set_state(ST_OPENING);
    return 1;
}

uint8_t door_state(void)      { return (uint8_t)state; }
uint8_t door_fail_count(void) { return fail_count; }

/* 블루투스에서 관리자 PIN이 틀렸을 때. 키패드·지문과 같은 실패 횟수에 더함
 * (LOCKED 상태에서만. 열려 있는 동안이나 잠금 중에는 세지 않음) */
void door_report_fail(uint8_t method)
{
    if (state == ST_LOCKED) auth_fail(method);
    if (state != ST_LOCKED) menu_exit();          /* 5회째라 LOCKOUT이 됐으면 키패드 메뉴도 닫음 */
}

/* [파트 E 추가] 블루투스 원격 열기. bt.c가 관리자 PIN을 확인한 뒤 부른다.
 *  - LOCKED 상태일 때만 동작 (LOCKOUT, 열리는 중/열림/닫히는 중이면 0 반환, 아무것도 안 함)
 *  - 키패드·지문 성공과 같은 auth_success()를 그대로 써서
 *    실패 횟수·잠금 단계 0으로 초기화, 기록(user_id, METHOD_BT, OK), LCD "Welcome! ID n"이 똑같이 됨
 *  - 키패드 관리자 메뉴가 열려 있었으면 여기서 닫음
 *    (door_task는 LOCKED일 때만 메뉴를 닫아서, 안 닫으면 문이 닫힌 뒤 메뉴 화면이 다시 나옴)
 *  - 열렸으면 1, 아니면 0 */
uint8_t door_remote_open(uint8_t user_id)
{
    if (state != ST_LOCKED) return 0;
    menu_exit();
    auth_success((int8_t)user_id, METHOD_BT);
    return state == ST_OPENING;
}
