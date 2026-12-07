/* flash.c — see flash.h. Every read of flash waits while flash is erased or programmed, and the
 * app runs from flash. So the code that starts an operation and waits for it runs from RAM
 * (ramfunc.h) and feeds the watchdog while it waits. BASEPRI holds off every interrupt but
 * those whose handlers are in RAM too: SysTick (priority 0) and the UARTs (1). That leaves the
 * USB console (2) waiting. The vector table is in RAM (board_early). Words go 32 bits at a time
 * (the board runs at 3.3 V). The ART caches are reset after each operation, so no stale line
 * is read back. */
#include "flash.h"
#include <string.h>
#include "stm32f2xx.h"
#include "ramfunc.h"
#include "slots.h"

#define ERRORS (FLASH_SR_WRPERR | FLASH_SR_PGAERR | FLASH_SR_PGPERR | FLASH_SR_PGSERR)
#define MASK   (2u << (8u - __NVIC_PRIO_BITS))   /* holds off priority 2 and lower */

static RAMFUNC uint32_t wait_done(void)
{
    while (FLASH->SR & FLASH_SR_BSY) IWDG->KR = 0xAAAA;
    uint32_t e = FLASH->SR & ERRORS;
    FLASH->SR = ERRORS | FLASH_SR_EOP;
    return e;
}

static RAMFUNC void caches_reset(void)
{
    uint32_t acr = FLASH->ACR, off = acr & ~(FLASH_ACR_ICEN | FLASH_ACR_DCEN);
    FLASH->ACR = off;
    FLASH->ACR = off | FLASH_ACR_ICRST | FLASH_ACR_DCRST;
    FLASH->ACR = off;
    FLASH->ACR = acr;
}

static RAMFUNC uint32_t ram_erase(uint32_t sector)
{
    FLASH->CR = FLASH_CR_PSIZE_1 | FLASH_CR_SER | (sector << FLASH_CR_SNB_Pos);
    FLASH->CR |= FLASH_CR_STRT;
    uint32_t e = wait_done();
    FLASH->CR = 0;
    caches_reset();
    return e;
}

static RAMFUNC uint32_t ram_program(uint32_t addr, const uint32_t *w, size_t words)
{
    uint32_t e = 0;
    FLASH->CR = FLASH_CR_PSIZE_1 | FLASH_CR_PG;
    for (size_t i = 0; i < words && !e; i++) {
        *(volatile uint32_t *)(addr + 4u * i) = w[i];
        __DSB();
        e = wait_done();
    }
    FLASH->CR = 0;
    caches_reset();
    return e;
}

static void unlock(void)
{
    if (FLASH->CR & FLASH_CR_LOCK) { FLASH->KEYR = 0x45670123u; FLASH->KEYR = 0xCDEF89ABu; }   /* keys to an unlocked flash: bus error */
    FLASH->SR = ERRORS | FLASH_SR_EOP;           /* no stale flag */
}
static void lock(void) { FLASH->CR = FLASH_CR_LOCK; }

bool flash_erase(int running, int sector)
{
    if (!slots_may_erase(running, sector)) return false;
    uint32_t b = __get_BASEPRI();
    __set_BASEPRI_MAX(MASK);
    unlock();
    uint32_t e = ram_erase((uint32_t)sector);
    lock();
    __set_BASEPRI(b);
    return e == 0;
}

bool flash_program(int running, uint32_t addr, const void *d, size_t n)
{
    if (!slots_may_program(running, addr, n)) return false;
    uint32_t buf[64];                            /* the words, in RAM and aligned, 256 bytes at a time */
    const uint8_t *s = d;
    uint32_t e = 0;
    while (n && !e) {
        size_t k = n > sizeof buf ? sizeof buf : n;
        memcpy(buf, s, k);
        uint32_t b = __get_BASEPRI();
        __set_BASEPRI_MAX(MASK);
        unlock();
        e = ram_program(addr, buf, k / 4);
        lock();
        __set_BASEPRI(b);
        addr += (uint32_t)k;
        s += k;
        n -= k;
    }
    return e == 0;
}
