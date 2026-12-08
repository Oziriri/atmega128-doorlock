/* store.h — 파트 D: 저장·기록 (내장 EEPROM 4KB)
 *
 * door.c 등이 쓰는 기본 함수는 iface.h에 있다:
 *   store_init, pin_check, user_get, access_allowed,
 *   log_add, log_task, fail_load, fail_save
 * 이 파일의 함수는 사용자 테이블·기록을 다른 파트가 읽고 고칠 때 쓴다.
 *
 * ---------------- EEPROM 메모리 맵 ----------------
 *  0x000  매직 'D'               ┐
 *  0x001  레이아웃 버전           ┘ 다르면 첫 부팅으로 보고 초기화
 *  0x002  실패 횟수
 *  0x003  잠금 단계
 *  0x004  기록 epoch (하위 4비트, 초기화할 때 +1 → 옛 기록 무효)
 *  0x005~0x00F  예비
 *  0x010~0x09F  사용자 16명 × 9바이트 (설계서 표, 아래 User 순서 그대로)
 *  0x0A0~0x0FF  예비 (관리자 설정 등)
 *  0x100~0xFFF  출입 기록 480건 × 8바이트 (원형 버퍼)
 *
 * 기록 1건 (8바이트):
 *   [0..3] 시각 (rtc_pack, 0 = 모름)
 *   [4]    user_id (0xFF = 알 수 없는 사용자)
 *   [5]    비트 0~1 수단(METHOD_*), 비트 2~3 결과(LOG_*), 비트 4~7 epoch
 *   [6..7] 순번 (하위, 상위). 0 ~ 65279, 칸 번호 = 순번 % 480
 *   순번을 가장 마지막에 쓰므로, 쓰다가 전원이 꺼진 칸은 무효로 보인다.
 *
 * EEPROM 1바이트 쓰기는 약 8.5ms 걸린다. 그래서 모든 쓰기는 RAM 큐에 넣고
 * log_task()가 한 바이트씩 쓴다. 실패 횟수는 큐보다 먼저 쓴다.
 * 사용자 테이블은 부팅 때 RAM으로 복사해 두고 RAM에서 읽는다.
 */
#ifndef STORE_H
#define STORE_H
#include <stdint.h>

#define USER_MAX      16        /* fp.h의 FP_MAX_USERS와 같아야 함 (지문 번호 = user_id) */
#define USER_VALID    0xA5
#define ROLE_USER     0
#define ROLE_ADMIN    1
#define HOUR_ANY      0xFF      /* start_hour가 이 값이면 시간 제한 없음 */
#define FP_NONE       0xFF      /* 지문 미등록 */

#define LOG_SLOTS     480

/* 오류 코드 (음수) */
#define STORE_OK          0
#define STORE_E_RANGE    (-1)   /* 번호나 값이 범위 밖 */
#define STORE_E_PIN      (-2)   /* PIN 형식 틀림 (4~8자리 숫자) */
#define STORE_E_DUP      (-3)   /* 다른 사용자와 PIN이 같음 */
#define STORE_E_ADMIN    (-4)   /* 마지막 관리자는 지우거나 일반으로 바꿀 수 없음 */
#define STORE_E_EMPTY    (-5)   /* 없는 사용자 */
#define STORE_E_FULL     (-6)   /* 빈 칸 없음 */

typedef struct {
    uint8_t valid;       /* USER_VALID면 사용 중 */
    uint8_t role;        /* ROLE_USER / ROLE_ADMIN */
    uint8_t fp_id;       /* 지문 저장 번호 (= user_id), FP_NONE = 미등록 */
    uint8_t start_hour;  /* 0~23, HOUR_ANY = 제한 없음 */
    uint8_t end_hour;    /* 0~23, 이 시각 "전까지" 허용 */
    uint8_t pin[4];      /* BCD 최대 8자리, 남는 자리는 0xF ("1234" → 12 34 FF FF) */
} User;                  /* 열림 각도는 모두 같음: config.h의 DOOR_OPEN_DEG */

typedef struct {
    uint32_t time;       /* rtc_unpack()으로 풀기, 0 = 시각 모름 */
    uint16_t seq;        /* 순번 */
    uint8_t  user_id;    /* 0xFF = 알 수 없는 사용자 */
    uint8_t  method;     /* METHOD_PIN / METHOD_FP / METHOD_BT */
    uint8_t  result;     /* LOG_FAIL / LOG_OK / LOG_DENIED */
} LogEntry;

/* ---- 사용자 테이블 읽기·쓰기·삭제 ----
 * 수정 예:  User u;  user_read(3, &u);  u.start_hour = 9;  u.end_hour = 18;  user_write(3, &u);
 * PIN 변경: pin_encode("4321", u.pin) 후 user_write
 * 사용자를 지울 때 지문도 같이 지우기: user_delete(id) 후 fp_delete_start(id) */
uint8_t user_read(uint8_t id, User *u);           /* 사용 중이면 1 */
int8_t  user_write(uint8_t id, const User *u);    /* STORE_OK 또는 오류 */
int8_t  user_add(const char *pin, uint8_t role);  /* 빈 칸에 추가 → 새 user_id, 실패하면 오류 */
int8_t  user_delete(uint8_t id);                  /* STORE_OK 또는 오류 */
uint8_t user_count(void);
uint8_t pin_encode(const char *pin, uint8_t out[4]);  /* 4~8자리 숫자면 1 */

/* ---- 출입 기록 읽기 ---- */
uint16_t log_count(void);                        /* 저장된 기록 수 (최대 480) */
uint8_t  log_read(uint16_t idx, LogEntry *e);    /* idx 0 = 가장 최근. 있으면 1 */

/* ---- 기타 ---- */
uint8_t  in_window(uint8_t now, uint8_t s, uint8_t e);  /* 시간대 판단 (설계서 코드) */
uint8_t  store_pending(void);                    /* 아직 EEPROM에 안 쓴 바이트 수 (0 = 전원 꺼도 안전) */
#endif
