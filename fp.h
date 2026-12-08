/* fp.h — 파트 C: 지문 센서 JM-101B (AS608 호환)
 *
 * door.c는 iface.h에 있는 두 함수만 쓴다:
 *   void   fp_task(void);    메인 루프에서 계속 호출
 *   int8_t fp_result(void);  AUTH_NONE(-1) / AUTH_FAIL(-2) / 0 이상 = user_id
 *
 * 아래 함수들은 main.c(초기화)와 관리자 메뉴(파트 F)용이다.
 * 지문 저장 번호(page) = user_id 로 맞춘다. (user 0의 지문 → 센서 0번 칸)
 */
#ifndef FP_H
#define FP_H
#include <stdint.h>

#define FP_MAX_USERS 16          /* 사용자 수 = 지문 검색 범위 0 ~ 15 */

typedef enum {
    FP_ENR_IDLE = 0,             /* 등록 안 하는 중 */
    FP_ENR_PLACE1,               /* 손가락 올려주세요 (1번째) */
    FP_ENR_REMOVE,               /* 손가락 떼주세요 */
    FP_ENR_PLACE2,               /* 다시 올려주세요 (2번째) */
    FP_ENR_SAVING,               /* 저장 중 */
    FP_ENR_DONE,                 /* 등록 성공 */
    FP_ENR_FAIL                  /* 등록 실패 (이유는 fp_msg()) */
} FpEnrollState;

void          fp_init(void);              /* main.c에서 sei() 전에 한 번 */
uint8_t       fp_online(void);            /* 센서가 응답하면 1 */
void          fp_scan_enable(uint8_t on); /* 관리자 메뉴 들어가면 0, 나오면 1 */

uint8_t       fp_enroll_start(uint8_t id);/* 등록 시작. 1 = 시작됨, 0 = 바쁨/범위 밖/센서 없음 */
FpEnrollState fp_enroll_state(void);      /* 등록 진행 상황 */
void          fp_enroll_cancel(void);

uint8_t       fp_delete_start(uint8_t id);/* 삭제 시작. 1 = 시작됨 */
int8_t        fp_delete_result(void);     /* -1 진행 중/없음, 0 실패, 1 성공 (한 번만 돌려줌) */

const char   *fp_msg(void);               /* LCD에 띄울 안내 문구 (16자 이내) */
#endif
