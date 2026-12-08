/* i2c.c — TWI(I2C) 드라이버. PD0 = SCL, PD1 = SDA
 * LCD(0x27/0x3F)와 RTC(0x68)가 같이 사용 */
#include "config.h"
#include <avr/io.h>
#include "i2c.h"

#define TW_STATUS (TWSR & 0xF8)

static uint8_t twi_wait(void)
{
    uint16_t t = 0;
    while (!(TWCR & (1 << TWINT))) {
        if (++t > 6000) {               /* 약 2~3ms 넘으면 포기 */
            TWCR = 0;                   /* TWI 리셋 */
            TWCR = (1 << TWEN);
            return 0;
        }
    }
    return 1;
}

void i2c_init(void)
{
    TWSR = 0;                           /* 분주 1 */
    TWBR = (uint8_t)((F_CPU / 100000UL - 16) / 2);   /* 16MHz: 72 */
    TWCR = (1 << TWEN);
}

uint8_t i2c_start(uint8_t addr, uint8_t read)
{
    TWCR = (1 << TWINT) | (1 << TWSTA) | (1 << TWEN);
    if (!twi_wait()) return 0;
    if (TW_STATUS != 0x08 && TW_STATUS != 0x10) return 0;   /* START / 반복 START */

    TWDR = (uint8_t)((addr << 1) | (read ? 1 : 0));
    TWCR = (1 << TWINT) | (1 << TWEN);
    if (!twi_wait()) return 0;
    return read ? (TW_STATUS == 0x40) : (TW_STATUS == 0x18); /* 주소 ACK */
}

uint8_t i2c_write(uint8_t data)
{
    TWDR = data;
    TWCR = (1 << TWINT) | (1 << TWEN);
    if (!twi_wait()) return 0;
    return TW_STATUS == 0x28;           /* 데이터 ACK */
}

uint8_t i2c_read(uint8_t ack)
{
    TWCR = (1 << TWINT) | (1 << TWEN) | (ack ? (1 << TWEA) : 0);
    if (!twi_wait()) return 0;
    return TWDR;
}

void i2c_stop(void)
{
    uint16_t t = 0;
    TWCR = (1 << TWINT) | (1 << TWSTO) | (1 << TWEN);
    while ((TWCR & (1 << TWSTO)) && ++t < 6000) { }
}

uint8_t i2c_probe(uint8_t addr)
{
    uint8_t ok = i2c_start(addr, 0);
    i2c_stop();
    return ok;
}
