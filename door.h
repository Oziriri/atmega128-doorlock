#ifndef DOOR_H
#define DOOR_H
#include <stdint.h>

typedef enum {
    ST_LOCKED = 0,
    ST_OPENING,
    ST_OPEN,
    ST_CLOSING,
    ST_LOCKOUT
} DoorState;

void door_init(void);   /* EEPROM의 실패 횟수 읽어서, 잠금 중이었으면 LOCKOUT부터 시작 */
void door_task(void);   /* 메인 상태머신 */
void ui_task(void);     /* LCD 버퍼 내용 + LED 갱신 */

/* ---- 파트 E(블루투스, bt.c)가 쓰는 함수 ---- */
void    door_report_fail(uint8_t method);  /* LOCKED일 때만 실패 횟수 +1 & 기록 (원래 door.c에 있던 함수, 선언만 추가) */
uint8_t door_remote_open(uint8_t user_id); /* LOCKED일 때만 원격 열기 (성공 처리는 키패드와 동일), 열리면 1 */
#endif
