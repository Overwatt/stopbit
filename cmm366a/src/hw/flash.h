/* flash.h — erasing and programming the chip's flash while the app runs from it (flash.c).
 * Only what slots_may_erase and slots_may_program allow the running slot is done: anything else
 * is refused, unwritten. */
#ifndef FLASH_H
#define FLASH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool flash_erase(int running, int sector);                                 /* 0.25 s to 2 s */
bool flash_program(int running, uint32_t addr, const void *d, size_t n);   /* n a multiple of 4 */
#endif
