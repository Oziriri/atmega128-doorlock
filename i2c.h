#ifndef I2C_H
#define I2C_H
#include <stdint.h>
/* 모든 함수는 성공 1, 실패 0 (응답 없으면 무한대기 대신 타임아웃) */
void    i2c_init(void);                    /* 100kHz */
uint8_t i2c_start(uint8_t addr, uint8_t read); /* 7비트 주소, read=1이면 읽기 */
uint8_t i2c_write(uint8_t data);
uint8_t i2c_read(uint8_t ack);             /* 파트 D(RTC)용: ack=1 계속, 0 마지막 */
void    i2c_stop(void);
uint8_t i2c_probe(uint8_t addr);           /* 그 주소에 기기가 있으면 1 */
#endif
