/* rtc.c — 파트 D: DS3231M RTC, I2C 주소 0x68 (LCD와 같은 버스, PD0/PD1)
 *
 *  레지스터 00h~06h: 초 분 시 요일 날짜 월 년 (BCD)
 *  0Eh 제어: bit7 EOSC — 1이면 배터리로 돌 때 시계가 멈춤 → 항상 0으로 둔다
 *  0Fh 상태: bit7 OSF  — 1이면 시계가 멈췄던 적 있음(첫 전원, 배터리 빠짐) → 시각 못 믿음
 *
 *  I2C는 LCD처럼 메인 루프에서만 쓴다(인터럽트에서 안 씀) → 둘이 겹칠 일 없음.
 *  읽기 한 번에 약 1ms. 인증할 때(log_add, access_allowed)만 읽는다.
 */
#include "config.h"
#include <string.h>
#include "i2c.h"
#include "rtc.h"

#define RTC_ADDR   0x68
#define REG_TIME   0x00
#define REG_CTRL   0x0E
#define REG_STAT   0x0F
#define CTRL_EOSC  0x80
#define STAT_OSF   0x80

#define ST_UNKNOWN RTC_ST_NONE     /* 아직 못 찾음 → 다음 읽기 때 다시 확인 */
#define ST_OK      RTC_ST_OK       /* 시각 정상 */
#define ST_OSF     RTC_ST_NOTSET   /* 응답은 하지만 시각을 못 믿음 (rtc_set 필요) */

static uint8_t rtc_state = ST_UNKNOWN;

/* ---------- 내부 함수 ---------- */

static uint8_t bcd2bin(uint8_t b) { return (uint8_t)((b >> 4) * 10 + (b & 0x0F)); }
static uint8_t bin2bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

static uint8_t rd_regs(uint8_t reg, uint8_t *buf, uint8_t n)
{
    uint8_t i, ok = 0;
    if (i2c_start(RTC_ADDR, 0) && i2c_write(reg) && i2c_start(RTC_ADDR, 1)) {  /* 반복 START */
        for (i = 0; i < n; i++)
            buf[i] = i2c_read((uint8_t)(i + 1 < n));   /* 마지막 바이트만 NACK */
        ok = 1;
    }
    i2c_stop();
    return ok;
}

static uint8_t wr_regs(uint8_t reg, const uint8_t *buf, uint8_t n)
{
    uint8_t i, ok = 0;
    if (i2c_start(RTC_ADDR, 0) && i2c_write(reg)) {
        ok = 1;
        for (i = 0; i < n; i++)
            if (!i2c_write(buf[i])) { ok = 0; break; }
    }
    i2c_stop();
    return ok;
}

static uint8_t days_in_month(uint8_t y, uint8_t m)
{
    static const uint8_t dim[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2 && (y % 4) == 0) return 29;      /* 2000~2099년은 4로 나누어떨어지면 윤년 */
    return dim[m - 1];
}

static uint8_t time_ok(const RtcTime *t)
{
    if (t->year > 99 || t->month < 1 || t->month > 12) return 0;
    if (t->day < 1 || t->day > days_in_month(t->year, t->month)) return 0;
    return t->hour < 24 && t->min < 60 && t->sec < 60;
}

/* 요일: 1 = 월 ... 7 = 일 (Sakamoto 방법) */
static uint8_t calc_wday(uint8_t y, uint8_t m, uint8_t d)
{
    static const uint8_t k[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    uint16_t yy = (uint16_t)(2000 + y);
    uint8_t w;
    if (m < 3) yy--;
    w = (uint8_t)((yy + yy / 4 - yy / 100 + yy / 400 + k[m - 1] + d) % 7);   /* 0 = 일 */
    return w ? w : 7;
}

/* ---------- 공개 함수 ---------- */

uint8_t rtc_init(void)
{
    uint8_t r[2];                               /* r[0] = 제어, r[1] = 상태 */
    rtc_state = ST_UNKNOWN;
    if (!rd_regs(REG_CTRL, r, 2)) return 0;     /* RTC 없음 → 배선 확인 */
    if (r[0] & CTRL_EOSC) {
        r[0] &= (uint8_t)~CTRL_EOSC;
        wr_regs(REG_CTRL, r, 1);
    }
    rtc_state = (r[1] & STAT_OSF) ? ST_OSF : ST_OK;
    return 1;
}

uint8_t rtc_read(RtcTime *t)
{
    uint8_t r[7], h;

    if (rtc_state == ST_UNKNOWN && !rtc_init()) return 0;
    if (!rd_regs(REG_TIME, r, 7)) { rtc_state = ST_UNKNOWN; return 0; }

    t->sec = bcd2bin(r[0] & 0x7F);
    t->min = bcd2bin(r[1] & 0x7F);
    if (r[2] & 0x40) {                          /* 12시간 모드로 돼 있으면 24시간으로 */
        h = bcd2bin(r[2] & 0x1F);
        if (h == 12) h = 0;
        if (r[2] & 0x20) h += 12;               /* PM */
    } else {
        h = bcd2bin(r[2] & 0x3F);
    }
    t->hour  = h;
    t->wday  = r[3] & 0x07;
    t->day   = bcd2bin(r[4] & 0x3F);
    t->month = bcd2bin(r[5] & 0x1F);            /* bit7(세기)는 무시: 2000~2099 */
    t->year  = bcd2bin(r[6]);
    return time_ok(t);                          /* 이상한 값(통신 잡음)이면 실패 */
}

uint8_t rtc_set(const RtcTime *t)
{
    uint8_t r[7], st;

    if (!time_ok(t)) return 0;
    if (rtc_state == ST_UNKNOWN) rtc_init();    /* EOSC 정리 */

    r[0] = bin2bcd(t->sec);
    r[1] = bin2bcd(t->min);
    r[2] = bin2bcd(t->hour);                    /* bit6 = 0 → 24시간 모드 */
    r[3] = calc_wday(t->year, t->month, t->day);
    r[4] = bin2bcd(t->day);
    r[5] = bin2bcd(t->month);
    r[6] = bin2bcd(t->year);
    if (!wr_regs(REG_TIME, r, 7)) return 0;

    if (!rd_regs(REG_STAT, &st, 1)) return 0;   /* OSF만 지우고 나머지 비트는 그대로 */
    st &= (uint8_t)~STAT_OSF;
    if (!wr_regs(REG_STAT, &st, 1)) return 0;

    rtc_state = ST_OK;
    return 1;
}

uint8_t rtc_valid(void)  { return rtc_state == ST_OK; }
uint8_t rtc_status(void) { return rtc_state; }

static char *put2(char *p, uint8_t v)
{
    *p++ = (char)('0' + (v / 10) % 10);
    *p++ = (char)('0' + v % 10);
    return p;
}

/* LCD·블루투스 공용 표시 형식. t가 NULL이거나 월이 0(= 시각 모름)이면 대시 */
void rtc_fmt(const RtcTime *t, char out[15])
{
    char *p = out;
    if (!t || t->month < 1 || t->month > 12) { strcpy(out, "--/-- --:--:--"); return; }
    p = put2(p, t->month); *p++ = '/';
    p = put2(p, t->day);   *p++ = ' ';
    p = put2(p, t->hour);  *p++ = ':';
    p = put2(p, t->min);   *p++ = ':';
    p = put2(p, t->sec);   *p = '\0';
}

/* 32비트 = 년6 | 월4 | 일5 | 시5 | 분6 | 초6  (2063년까지) */
uint32_t rtc_pack(const RtcTime *t)
{
    if (!time_ok(t)) return 0;
    return ((uint32_t)(t->year & 0x3F) << 26) | ((uint32_t)t->month << 22) |
           ((uint32_t)t->day << 17) | ((uint32_t)t->hour << 12) |
           ((uint32_t)t->min << 6) | t->sec;
}

void rtc_unpack(uint32_t p, RtcTime *t)
{
    t->year  = (uint8_t)((p >> 26) & 0x3F);
    t->month = (uint8_t)((p >> 22) & 0x0F);     /* 0이면 "시각 모름" */
    t->day   = (uint8_t)((p >> 17) & 0x1F);
    t->hour  = (uint8_t)((p >> 12) & 0x1F);
    t->min   = (uint8_t)((p >> 6) & 0x3F);
    t->sec   = (uint8_t)(p & 0x3F);
    t->wday  = (t->month >= 1 && t->month <= 12) ? calc_wday(t->year, t->month, t->day) : 0;
}
