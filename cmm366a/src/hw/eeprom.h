/* eeprom.h — the 24C32 (4 KB, 32-byte pages, 2-byte addresses) at 0x50 on PB8 (SCL) /
 * PB9 (SDA). Bit-banged I2C at a little under 100 kHz (timed by TIM2: call after board_init);
 * blocking, so use it at start-up and on a settings save only. A byte takes about 0.1 ms, a
 * page write about 4 ms plus the chip's write cycle. Both feed the watchdog as they go (after
 * each page written, every 256 bytes read), so a long operation can't trip it. */
#ifndef EEPROM_H
#define EEPROM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EEPROM_SIZE 4096u
#define EEPROM_PAGE 32u

void eeprom_init(void);
bool eeprom_read(uint16_t addr, uint8_t *d, size_t n);
/* Splits at page boundaries and waits for each write cycle (ACK polling, at most 20 ms). */
bool eeprom_write(uint16_t addr, const uint8_t *d, size_t n);

#endif
