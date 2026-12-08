/* iface.h — 팀 공통 인터페이스 (설계서 "먼저 합의할 인터페이스")
 * 파트 B는 이 함수들을 "부르기만" 한다. 실제 구현은 C, D가 만든다.
 * 그 전까지는 stubs.c의 임시 버전으로 동작한다. */
#ifndef IFACE_H
#define IFACE_H
#include <stdint.h>

#define AUTH_NONE  (-1)   /* 아직 결과 없음 */
#define AUTH_FAIL  (-2)   /* 인증 실패 */
/* 0 이상 = user_id */

#define METHOD_PIN 0
#define METHOD_FP  1
#define METHOD_BT  2

/* --- 파트 C (지문) --- */
void   fp_task(void);
int8_t fp_result(void);                  /* 새 결과를 한 번만 돌려줌 */

/* --- 파트 D (저장·기록) --- */
/* log_add의 ok 값 */
#define LOG_FAIL   0      /* 인증 실패 */
#define LOG_OK     1      /* 인증 성공, 문 열림 */
#define LOG_DENIED 2      /* 인증은 맞았지만 출입 가능 시간이 아님 (실패 횟수에 안 넣음) */

void    store_init(void);
int8_t  pin_check(const char *pin);      /* 맞으면 user_id, 틀리면 AUTH_FAIL */
uint8_t user_get(uint8_t user_id, uint8_t *angle, uint8_t *role);  /* 있으면 1 */
uint8_t access_allowed(uint8_t user_id); /* 지금 출입 가능한 시간이면 1 (RTC 읽음, 약 1ms) */
void    log_add(uint8_t user_id, uint8_t method, uint8_t ok);
void    log_task(void);
/* 실패 횟수·잠금 단계: 전원 꺼도 유지돼야 함 (EEPROM) */
void    fail_load(uint8_t *count, uint8_t *level);
void    fail_save(uint8_t count, uint8_t level);

/* --- 파트 E (블루투스, 선택) --- */
void bt_task(void);

/* --- 파트 B가 제공 (E의 $OPEN, $STATUS용) --- */
uint8_t door_open(uint8_t angle);        /* 잠김 상태일 때만 열림, 성공 1 */
uint8_t door_state(void);                /* DoorState 값 */
uint8_t door_fail_count(void);

#endif
