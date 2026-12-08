/* tick.c — Timer3 CTC로 정확히 1ms마다 카운트
 * 12MHz / 8 = 1.5MHz → 1500클럭 = 1ms → OCR3A = 1499 */
#include "config.h"
#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/atomic.h>
#include "tick.h"

static volatile uint32_t ms_count = 0;

ISR(TIMER3_COMPA_vect)
{
    ms_count++;
}

void tick_init(void)
{
    TCCR3A = 0;
    TCCR3B = (1 << WGM32) | (1 << CS31);    /* CTC(모드 4), 분주 8 */
    OCR3A  = (uint16_t)(F_CPU / 8 / 1000 - 1);   /* 16MHz: 1999 */
    ETIMSK |= (1 << OCIE3A);                /* Timer3 인터럽트는 ETIMSK에 있음 */
}

uint32_t millis(void)
{
    uint32_t t;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { t = ms_count; }  /* 4바이트를 읽는 도중 값이 바뀌지 않게 */
    return t;
}
