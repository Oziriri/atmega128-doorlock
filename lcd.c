/* lcd.c — I2C 1602 LCD (PCF8574 백팩, 4비트 모드)
 * 백팩 핀: P0=RS, P1=RW, P2=EN, P3=백라이트, P4~P7=D4~D7
 *
 * 논블로킹 방식: lcd_line()은 RAM 버퍼만 바꾸고,
 * lcd_task()가 화면과 다른 글자를 호출당 1개씩만 보낸다(약 1ms). */
#include "config.h"
#include <avr/io.h>
#include <util/delay.h>
#include "i2c.h"
#include "lcd.h"

#define LCD_RS 0x01
#define LCD_EN 0x04
#define LCD_BL 0x08

static uint8_t lcd_addr = 0;
static char    want[2][16];      /* 보여주고 싶은 내용 */
static char    shown[2][16];     /* 실제 LCD에 있는 내용 */
static uint8_t cur_pos = 0xFF;   /* LCD 커서 위치 (0~31), 0xFF = 모름 */

/* 한 바이트를 4비트씩 두 번, EN 펄스와 함께 한 번의 I2C 전송으로 보냄 */
static void lcd_send(uint8_t val, uint8_t rs)
{
    uint8_t hi = (val & 0xF0) | LCD_BL | (rs ? LCD_RS : 0);
    uint8_t lo = ((val << 4) & 0xF0) | LCD_BL | (rs ? LCD_RS : 0);
    if (i2c_start(lcd_addr, 0)) {
        i2c_write(hi | LCD_EN);
        i2c_write(hi);
        i2c_write(lo | LCD_EN);
        i2c_write(lo);
    }
    i2c_stop();
}

/* 초기화 전용: 상위 4비트만 보냄 */
static void lcd_nibble(uint8_t n)
{
    uint8_t v = (n & 0xF0) | LCD_BL;
    if (i2c_start(lcd_addr, 0)) {
        i2c_write(v | LCD_EN);
        i2c_write(v);
    }
    i2c_stop();
}

uint8_t lcd_init(void)
{
    uint8_t r, c;

    if (i2c_probe(0x27))      lcd_addr = 0x27;
    else if (i2c_probe(0x3F)) lcd_addr = 0x3F;
    else return 0;            /* LCD 못 찾음 → 배선 확인 */

    _delay_ms(50);            /* 전원 켜진 뒤 LCD 준비 시간 (부팅 때만 기다림) */
    lcd_nibble(0x30); _delay_ms(5);
    lcd_nibble(0x30); _delay_us(150);
    lcd_nibble(0x30); _delay_us(150);
    lcd_nibble(0x20); _delay_us(150);   /* 4비트 모드로 전환 */

    lcd_send(0x28, 0);        /* 4비트, 2줄, 5x8 글꼴 */
    lcd_send(0x0C, 0);        /* 화면 ON, 커서 OFF */
    lcd_send(0x01, 0);        /* 화면 지우기 */
    _delay_ms(2);
    lcd_send(0x06, 0);        /* 글자 쓰면 커서 오른쪽으로 */

    for (r = 0; r < 2; r++)
        for (c = 0; c < 16; c++) { want[r][c] = ' '; shown[r][c] = ' '; }
    cur_pos = 0;
    return lcd_addr;
}

void lcd_line(uint8_t row, const char *s)
{
    uint8_t c;
    if (row > 1) return;
    for (c = 0; c < 16; c++) {
        if (*s) want[row][c] = *s++;
        else    want[row][c] = ' ';   /* 남는 칸은 공백으로 지움 */
    }
}

void lcd_task(void)
{
    uint8_t i, r, c;
    if (!lcd_addr) return;

    for (i = 0; i < 32; i++) {
        r = i >> 4; c = i & 0x0F;
        if (want[r][c] != shown[r][c]) {
            if (cur_pos != i)
                lcd_send(0x80 | (r ? 0x40 : 0x00) | c, 0);  /* 커서 이동 */
            lcd_send((uint8_t)want[r][c], 1);
            shown[r][c] = want[r][c];
            cur_pos = (c == 15) ? 0xFF : (uint8_t)(i + 1);  /* 줄 끝에서는 위치 다시 지정 */
            return;                                         /* 한 번에 한 글자만 */
        }
    }
}
