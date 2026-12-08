#ifndef LCD_H
#define LCD_H
#include <stdint.h>
uint8_t lcd_init(void);          /* 부팅 때 한 번. 찾은 I2C 주소 반환(0이면 못 찾음) */
void    lcd_line(uint8_t row, const char *s);  /* 화면 버퍼에 한 줄 쓰기 (즉시 반환) */
void    lcd_task(void);          /* 메인 루프: 바뀐 글자를 한 번에 하나씩 LCD로 전송 */
#endif
