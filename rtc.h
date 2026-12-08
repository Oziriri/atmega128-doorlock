/* rtc.h — 파트 D: DS3231M RTC (I2C 0x68)
 *
 * 시각은 2000~2099년만 다룬다 (year = 0~99).
 * DS3231M은 처음 전원을 받거나 백업 배터리가 빠지면 OSF 비트가 켜진다.
 * 그때 시각은 믿을 수 없으므로 rtc_valid()가 0을 돌려준다. rtc_set()으로 맞추면 다시 1.
 */
#ifndef RTC_H
#define RTC_H
#include <stdint.h>

typedef struct {
    uint8_t year;    /* 0~99 → 2000~2099 */
    uint8_t month;   /* 1~12 */
    uint8_t day;     /* 1~31 */
    uint8_t hour;    /* 0~23 */
    uint8_t min;     /* 0~59 */
    uint8_t sec;     /* 0~59 */
    uint8_t wday;    /* 1 = 월 ... 7 = 일 (rtc_set이 날짜로 계산해서 넣음) */
} RtcTime;

uint8_t  rtc_init(void);                     /* store_init()이 부름. 찾으면 1 */
uint8_t  rtc_read(RtcTime *t);               /* I2C로 읽기 (약 1ms). 성공 1 */
uint8_t  rtc_set(const RtcTime *t);          /* 시각 설정 + OSF 지움. 성공 1 */
uint8_t  rtc_valid(void);                    /* 시각을 믿을 수 있으면 1 */

#define RTC_ST_NONE    0                     /* 응답 없음 → 배선·풀업 확인 */
#define RTC_ST_OK      1                     /* 시각 정상 */
#define RTC_ST_NOTSET  2                     /* 응답은 하지만 시각 안 맞춤(OSF) → 시계는 가고 있음 */
uint8_t  rtc_status(void);                   /* RTC_ST_* */
void     rtc_fmt(const RtcTime *t, char out[15]);   /* "MM/DD hh:mm:ss", 모르면 "--/-- --:--:--" */

uint32_t rtc_pack(const RtcTime *t);         /* 기록용 4바이트 (0 = 시각 모름) */
void     rtc_unpack(uint32_t p, RtcTime *t);
#endif
