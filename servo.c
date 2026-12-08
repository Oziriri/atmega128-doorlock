/* servo.c — MG90S, Timer1 Fast PWM 모드 14, OC1A = PB5
 * 16MHz / 8 = 2MHz, ICR1 = 39999 → 40000클럭 = 20ms(50Hz)
 * OCR1A 2000 = 1ms, 4000 = 2ms  (값은 config.h의 SERVO_MIN/MAX)
 *
 * 주의: ATmega128은 ICR1을 TOP으로 쓰는 모드(14)를 먼저 설정해야 ICR1에 값이 써진다.
 *       (데이터시트 "ICRn can only be written when using a WGM mode that uses ICRn for TOP")
 *       순서가 바뀌면 ICR1 = 0으로 남아 펄스가 안 나온다. */
#include "config.h"
#include <avr/io.h>
#include "tick.h"
#include "servo.h"

static uint8_t  cur_deg    = SERVO_CLOSED_DEG;
static uint8_t  target_deg = SERVO_CLOSED_DEG;
static uint8_t  started    = 0;
static uint32_t last_step  = 0;

static void servo_write(uint8_t deg)
{
    if (deg > 180) deg = 180;
    OCR1A = (uint16_t)(SERVO_MIN + (uint32_t)(SERVO_MAX - SERVO_MIN) * deg / 180);
}

void servo_init(void)
{
    DDRB  |= (1 << PB5);
    PORTB &= (uint8_t)~(1 << PB5);
    TCCR1A = (1 << WGM11);                     /* ① 모드 14 먼저 (핀 출력 COM1A는 아직 끔) */
    TCCR1B = (1 << WGM13) | (1 << WGM12);      /*    클럭은 아직 정지 */
    ICR1   = (uint16_t)(F_CPU / 8 / 50 - 1);   /* ② 그다음 주기: 16MHz → 39999 (20ms) */
    servo_write(cur_deg);                      /* ③ 펄스 폭 */
    TCNT1  = 0;
    TCCR1B |= (1 << CS11);                     /* ④ 분주 8로 타이머 시작 */
}

void servo_task(void)
{
    uint32_t now = millis();

    if (!started) {                       /* 부팅 직후 1초 뒤에 PWM 출력 시작 */
        if (now < SERVO_START_MS) return;
        TCCR1A |= (1 << COM1A1);          /* OC1A 비반전 출력 ON */
        started = 1;
        last_step = now;
        return;
    }

    if ((uint32_t)(now - last_step) < 20) return;
    last_step = now;

    if (cur_deg < target_deg) {
        cur_deg = (uint8_t)((target_deg - cur_deg > SERVO_STEP_DEG) ? cur_deg + SERVO_STEP_DEG : target_deg);
        servo_write(cur_deg);
    } else if (cur_deg > target_deg) {
        cur_deg = (uint8_t)((cur_deg - target_deg > SERVO_STEP_DEG) ? cur_deg - SERVO_STEP_DEG : target_deg);
        servo_write(cur_deg);
    }
}

void servo_set_target(uint8_t deg)
{
    target_deg = (deg > 180) ? 180 : deg;
}

uint8_t servo_at_target(void) { return started && cur_deg == target_deg; }
uint8_t servo_angle(void)     { return cur_deg; }