/* led.c — PA0 초록(열림), PA1 빨강(잠금 차단). 330Ω 직렬 */
#include "config.h"
#include <avr/io.h>
#include "led.h"

static void led_set(uint8_t bit, uint8_t on)
{
    if (LED_ACTIVE_LOW) on = !on;
    if (on) PORTA |= (uint8_t)(1 << bit);
    else    PORTA &= (uint8_t)~(1 << bit);
}

void led_init(void)
{
    DDRA |= (1 << PA0) | (1 << PA1);
    led_set(PA0, 0);
    led_set(PA1, 0);
}

void led_green(uint8_t on) { led_set(PA0, on); }
void led_red(uint8_t on)   { led_set(PA1, on); }
