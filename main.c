/* main.c — ATmega128 지문 도어락, 파트 B 기본 펌웨어
 * 메인 루프는 절대 기다리지 않는다: 각 task가 "할 일 있으면 조금 하고 바로 리턴" */
#include "config.h"
#include <avr/io.h>
#include <avr/interrupt.h>
#include "tick.h"
#include "i2c.h"
#include "lcd.h"
#include "keypad.h"
#include "servo.h"
#include "led.h"
#include "door.h"
#include "iface.h"
#include "fp.h"

int main(void)
{
    led_init();
    keypad_init();
    servo_init();          /* PWM 출력은 부팅 1초 뒤 servo_task가 켬 */
    tick_init();
    i2c_init();
    fp_init();             /* 지문 센서 USART1 (파트 C) */
    sei();                 /* 인터럽트 ON (1ms 틱 시작) */

    if (!lcd_init()) {
        led_red(1);        /* LCD 못 찾음: 빨강 LED 켜짐 → I2C 배선 확인 */
    }
    store_init();
    door_init();

    while (1) {
        keypad_task();     /* 10ms마다 스캔 */
        fp_task();         /* 지문 (파트 C) */
        bt_task();         /* 블루투스 (파트 E, 선택) */
        log_task();        /* EEPROM 기록 (파트 D) */
        door_task();       /* 메인 상태머신 */
        servo_task();      /* 서보 20ms마다 이동 */
        ui_task();         /* 화면 내용·LED 결정 */
        lcd_task();        /* 바뀐 글자 1개씩 LCD로 전송 */
    }
}
