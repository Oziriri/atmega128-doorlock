/* keypad.c — 4x4 키패드, PORTC
 *   PC0~PC3 = 행(R1~R4), 한 줄씩 LOW로 내림
 *   PC4~PC7 = 열(C1~C4), 내부 풀업 입력 → 눌리면 LOW
 * 멤브레인 키패드 핀 순서는 제품마다 다르니 멀티미터로 확인 후 배선!
 * 10ms마다 4행 전체를 훑고, 같은 결과가 3번 연속이면 확정(디바운싱). */
#include "config.h"
#include <avr/io.h>
#include <util/delay.h>
#include "tick.h"
#include "keypad.h"

static const char keymap[4][4] = {
    {'1', '2', '3', 'A'},
    {'4', '5', '6', 'B'},
    {'7', '8', '9', 'C'},
    {'*', '0', '#', 'D'},
};

static uint32_t last_scan = 0;
static char     last_raw  = 0;     /* 직전 스캔 결과 */
static uint8_t  same_cnt  = 0;     /* 같은 결과가 몇 번 연속인지 */
static char     stable    = 0;     /* 확정된 상태 */

#define KEYQ_SIZE 8
static char    keyq[KEYQ_SIZE];
static uint8_t q_head = 0, q_tail = 0;

void keypad_init(void)
{
    DDRC  = 0x00;          /* 일단 전부 입력 */
    PORTC = 0xFF;          /* 전부 풀업 */
}

static char scan_raw(void)
{
    uint8_t row, col, cols;
    char found = 0;

    for (row = 0; row < 4; row++) {
        DDRC  = (uint8_t)(1 << row);          /* 이 행만 출력 */
        PORTC = (uint8_t)(0xFF & ~(1 << row));/* 이 행만 LOW, 나머지 풀업 */
        _delay_us(5);                         /* 신호 안정 (5us라 메인 루프에 영향 없음) */
        cols = (uint8_t)((PINC >> 4) & 0x0F);
        for (col = 0; col < 4; col++) {
            if (!(cols & (1 << col)) && !found)
                found = keymap[row][col];     /* 여러 개 눌리면 첫 번째만 */
        }
    }
    DDRC  = 0x00;
    PORTC = 0xFF;
    return found;
}

void keypad_task(void)
{
    char raw;
    uint32_t now = millis();
    if ((uint32_t)(now - last_scan) < 10) return;
    last_scan = now;

    raw = scan_raw();
    if (raw == last_raw) {
        if (same_cnt < 2) same_cnt++;
    } else {
        last_raw = raw;
        same_cnt = 0;
    }

    if (same_cnt >= 2 && raw != stable) {     /* 3번 연속 같음 → 확정 */
        stable = raw;
        if (raw) {                            /* 눌린 순간만 큐에 넣기 */
            uint8_t next = (uint8_t)((q_head + 1) % KEYQ_SIZE);
            if (next != q_tail) { keyq[q_head] = raw; q_head = next; }
        }
    }
}

char keypad_get(void)
{
    char k;
    if (q_head == q_tail) return 0;
    k = keyq[q_tail];
    q_tail = (uint8_t)((q_tail + 1) % KEYQ_SIZE);
    return k;
}
