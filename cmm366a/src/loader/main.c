/* main.c — the CMM366A loader, in sector 0 (at most 16 KB). It picks the slot to start
 * (slots_choose), or hands over to the ROM's USB bootloader if no image is intact, even when
 * checked again at the reset clock. It has no network and no USB stack, and only USB DFU
 * writes it.
 * docs/superpowers/specs/2026-12-07-cmm366a-loader-design.md, "The loader". */
#include <string.h>
#include "stm32f2xx.h"
#include "clock.h"
#include "fw_id.h"
#include "slots.h"
#include "version.h"

extern const uint32_t g_pfnVectors[];
extern uint32_t _image_end;

__attribute__((section(".fw_id"), used))
const fw_id_t g_fw_id = {FW_ID_MAGIC_LOADER, (uint32_t)g_pfnVectors, FW_VERSION, (uint32_t)&_image_end};

static uint32_t bkp_read(int i) { return (&RTC->BKP0R)[i]; }
static void bkp_write(int i, uint32_t v)
{
    PWR->CR |= PWR_CR_DBP;                     /* the backup domain is write-protected after reset */
    (&RTC->BKP0R)[i] = v;
    PWR->CR &= ~PWR_CR_DBP;
}

/* Starts the image whose vector table is at `vectors`. */
static void jump(uint32_t vectors) __attribute__((noreturn));
static void jump(uint32_t vectors)
{
    uint32_t sp = ((const uint32_t *)vectors)[0], pc = ((const uint32_t *)vectors)[1];
    SCB->VTOR = vectors;
    __set_MSP(sp);
    __DSB();
    __ISB();
    ((void (*)(void))pc)();
    for (;;) {}
}

static void rom_dfu(void) __attribute__((noreturn));
static void rom_dfu(void)
{
    clock_reset();
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;
    SYSCFG->MEMRMP = 1;                        /* system memory at 0x00000000 */
    for (int i = 0; i < 8; i++) { NVIC->ICER[i] = 0xFFFFFFFFu; NVIC->ICPR[i] = 0xFFFFFFFFu; }
    __enable_irq();                            /* the ROM expects the state after a reset: nothing can fire, SysTick is off */
    jump(0x1FFF0000u);
}

/* slots_choose's flag words: each from blank to the value given, from code in flash (the CPU
 * waits while each is written; nothing else runs). */
static bool program(void *ctx, uint32_t addr, const void *d, size_t n)
{
    (void)ctx;
    const uint32_t errors = FLASH_SR_WRPERR | FLASH_SR_PGAERR | FLASH_SR_PGPERR | FLASH_SR_PGSERR;
    bool ok = true;
    if (FLASH->CR & FLASH_CR_LOCK) {           /* a wrong key sequence faults; the ROM may have left it unlocked */
        FLASH->KEYR = 0x45670123u;
        FLASH->KEYR = 0xCDEF89ABu;
    }
    FLASH->SR = errors | FLASH_SR_EOP;         /* stale flags from before */
    for (size_t i = 0; i < n && ok; i += 4) {
        uint32_t w;
        memcpy(&w, (const uint8_t *)d + i, 4);
        FLASH->CR = FLASH_CR_PSIZE_1 | FLASH_CR_PG;     /* 32 bits at a time (3.3 V) */
        *(volatile uint32_t *)(addr + i) = w;
        while (FLASH->SR & FLASH_SR_BSY) {}
        ok = !(FLASH->SR & errors);
        FLASH->SR = errors | FLASH_SR_EOP;
    }
    FLASH->CR = FLASH_CR_LOCK;
    uint32_t acr = FLASH->ACR, off = acr & ~(FLASH_ACR_ICEN | FLASH_ACR_DCEN);
    FLASH->ACR = off;                          /* reset the ART caches, as the app does after each write, */
    FLASH->ACR = off | FLASH_ACR_ICRST | FLASH_ACR_DCRST;   /* so slots_choose's read-back sees the */
    FLASH->ACR = off;                          /* word just written, not a stale cached blank */
    FLASH->ACR = acr;
    return ok;
}

/* The watchdog at its longest (about 32 s): the app shortens it once its start-up is done. */
static void watchdog_start(void)
{
    IWDG->KR = 0x5555;
    IWDG->PR = 6;
    IWDG->RLR = 0xFFF;
    IWDG->KR = 0xAAAA;
    IWDG->KR = 0xCCCC;
}

int main(void)
{
    __disable_irq();                           /* the app enables them (board_early) */
    SysTick->CTRL = 0;
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;
    uint32_t csr = RCC->CSR;
    bkp_write(BKP_CSR, csr);                   /* the app reports why it started from this */
    RCC->CSR |= RCC_CSR_RMVF;
    if (bkp_read(BKP_REQ) == BKP_DFU_MAGIC) {
        bkp_write(BKP_REQ, 0);
        rom_dfu();
    }
    clock_init();
    uint32_t crashes = csr & (RCC_CSR_PORRSTF | RCC_CSR_BORRSTF) ? 0 : bkp_read(BKP_CRASHES);
    static const flash_io_t io = {(const uint8_t *)FLASH_ADDR, NULL, program, NULL};
    slots_choice_t c = slots_choose(&io, crashes);
    if (c.slot < 0) {                          /* nothing intact at 120 MHz: once more on the internal RC
                                                  (16 MHz, no wait states), in case the fast clock misread flash */
        clock_reset();
        c = slots_choose(&io, crashes);
    }
    if (c.slot < 0) {                          /* nothing intact: USB DFU, without the BOOT0 button */
        bkp_write(BKP_START, BKP_START_TAG | (uint32_t)START_NONE << 8 | 0xFFu);
        rom_dfu();
    }
    if (c.reset_crashes) crashes = 0;
    bkp_write(BKP_CRASHES, crashes + 1);       /* the app sets it to 0 after 30 s up */
    bkp_write(BKP_START, BKP_START_TAG | (uint32_t)c.how << 8 | (uint32_t)c.slot);
    watchdog_start();
    clock_reset();
    for (int i = 0; i < 8; i++) { NVIC->ICER[i] = 0xFFFFFFFFu; NVIC->ICPR[i] = 0xFFFFFFFFu; }
    jump(slot_addr(c.slot));
}
