#ifndef SERVO_H
#define SERVO_H
#include <stdint.h>
void    servo_init(void);
void    servo_task(void);            /* 메인 루프: 20ms마다 목표 각도로 조금씩 */
void    servo_set_target(uint8_t deg);
uint8_t servo_at_target(void);       /* 목표에 도착했으면 1 */
uint8_t servo_angle(void);           /* 현재 각도 */
#endif
