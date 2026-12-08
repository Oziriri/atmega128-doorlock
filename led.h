#ifndef LED_H
#define LED_H
#include <stdint.h>
void led_init(void);
void led_green(uint8_t on);
void led_red(uint8_t on);
#endif
