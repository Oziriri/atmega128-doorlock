/* config.h — 프로젝트 공통 설정 (모든 .c 파일이 제일 먼저 include) */
#ifndef CONFIG_H
#define CONFIG_H

#ifndef F_CPU
#define F_CPU 16000000UL        /* 빨간 보드 크리스탈 16MHz */
#endif

/* ---- 서보 (실측 후 보정) ---- */
#define SERVO_MIN        2000   /* 1ms  @16MHz, 분주 8 */
#define SERVO_MAX        6000   /* 0°→90° 명령에 실제로 약 90° 돌도록 보정 */
#define SERVO_CLOSED_DEG 0      /* 닫힘 각도 */
#define SERVO_STEP_DEG   2      /* 20ms마다 움직일 각도 */
#define SERVO_START_MS   1000   /* 부팅 후 PWM 시작까지 대기 */

/* ---- 문 동작 ---- */
#define DOOR_OPEN_DEG    90     /* 열림 각도 (모든 사용자 공통, 문 모형에서 실측 후 조정) */
#define OPEN_HOLD_MS     5000   /* 열린 뒤 자동으로 닫힐 때까지 */
#define MSG_SHOW_MS      1500   /* "Wrong PIN" 같은 안내 표시 시간 */

/* ---- 비밀번호 / 잠금 ---- */
#define PIN_MIN_LEN      4
#define PIN_MAX_LEN      8
#define FAIL_LIMIT       5      /* 5회 실패 → LOCKOUT */

/* ---- 저장·기록 (파트 D) ---- */
#define RTC_FAIL_ALLOW   0      /* RTC 시각을 못 믿을 때 시간 제한 있는 사용자를: 0 = 거부, 1 = 허용
                                 * (관리자와 제한 없는 사용자는 항상 허용) */

/* ---- LED (PA0 초록, PA1 빨강) ----
 * 보드 테스트 LED처럼 LOW일 때 켜지는 배선이면 1로 바꾸기 */
#define LED_ACTIVE_LOW   0

#endif
