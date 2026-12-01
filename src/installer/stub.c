/* stub.c: the first code of the N580 installer file, started in place by the stock boot code.
 *
 * What the boot code leaves: the payload mapped from QSPI flash at 0x90001000, caches off, MPU
 * reset, VTOR = 0x90001000, MSP and PC from the first two words, clocks as it set them (HSI or
 * the PLL: we use whatever is there). Nothing feeds the board's watchdog (SP706 on PC10, about
 * 1.6 s, never under 1.0 s) from the jump on, so this code does, every 4 KB it copies and every 1 KB it sums.
 *
 * It copies the install program, the application and the loader (the table at 0x90002000, made
 * by tools/mkinstaller.py) into RAM, checks their CRC-32, fills the install program's mailbox,
 * and jumps to the install program. It uses no HAL, no startup file, no static data and no
 * library: it must fit in the 4 KB the file gives it, and everything it reads must be in them
 * (code and constants, no literals or tables elsewhere), not in RAM but its stack and the
 * destinations. Built with -nostartfiles -nostdlib and linker/installer_xip.ld.
 *
 * ON ANY FAILURE (no table, a size over its limit, a CRC that does not match) the stub stops
 * feeding the watchdog and spins. The SP706 resets the board in about 1.6 s, and the stock boot
 * code counts the failed start, as it does for any image that does not come up. */
#include <stdint.h>
#include "stm32h7xx.h"
#include "wdt.h"
#include "crc32.h"
#include "install.h"

#define TABLE_ADDR   0x90002000u
#define TABLE_MAGIC  0x4254534Eu             /* "NSTB" little-endian */

#define INSTALL_ADDR 0x24060000u
#define INSTALL_MAX  0x20000u
#define APP_ADDR     0x24000000u
#define APP_MAX      0x60000u
#define LOADER_ADDR  0x30020000u
#define LOADER_MAX   (0x20000u - 32u)        /* the install program pads its flash write past the end */
#define STEP         4096u                   /* copy: feed every 4 KB */
#define CRC_STEP     1024u                   /* CRC: every 1 KB (caches are off: each instruction is a QSPI read) */

typedef struct { uint32_t offset, size; } piece_t;
typedef struct { uint32_t magic; piece_t p[3]; uint32_t crc; } table_t;

__attribute__((noreturn)) static void hang(void)
{
    for (;;) { }                       /* no watchdog feed: the board resets */
}

static void feed(void) { wdt_feed(); }

/* Words, from 4-byte aligned XIP flash to RAM; feed every 4 KB. */
static void copy(uint32_t dst, uint32_t src, uint32_t n)
{
    volatile const uint32_t *s = (volatile const uint32_t *)src;
    volatile uint32_t *d = (volatile uint32_t *)dst;
    for (uint32_t i = 0; i < n; i += 4) {
        *d++ = *s++;
        if ((i & (STEP - 1)) == STEP - 4) feed();
    }
}

static uint32_t crc_of(uint32_t crc, uint32_t addr, uint32_t n)
{
    while (n) {
        uint32_t k = n > CRC_STEP ? CRC_STEP : n;
        crc = crc32_update(crc, (const uint8_t *)addr, k);
        addr += k; n -= k;
        feed();
    }
    return crc;
}

__attribute__((noreturn)) void stub_reset(void)
{
    __asm volatile("cpsid i");
    wdt_init();                        /* GPIOC clock, PC10 push-pull output */
    RCC->AHB2ENR |= RCC_AHB2ENR_D2SRAM1EN | RCC_AHB2ENR_D2SRAM2EN | RCC_AHB2ENR_D2SRAM3EN;
    (void)RCC->AHB2ENR;                /* the clocks are running a few cycles later */

    const table_t *t = (const table_t *)TABLE_ADDR;
    static const uint32_t max[3] = { INSTALL_MAX, APP_MAX, LOADER_MAX };
    static const uint32_t dst[3] = { INSTALL_ADDR, APP_ADDR, LOADER_ADDR };
    if (t->magic != TABLE_MAGIC) hang();
    for (int i = 0; i < 3; i++) {
        uint32_t o = t->p[i].offset, n = t->p[i].size;
        if (n == 0 || n > max[i] || (o & 3) || o < 0x1040u || o > 0x163000u - n) hang();
    }

    for (int i = 0; i < 3; i++)
        copy(dst[i], 0x90001000u + t->p[i].offset, (t->p[i].size + 3) & ~3u);
    uint32_t crc = 0;
    for (int i = 0; i < 3; i++) crc = crc_of(crc, dst[i], t->p[i].size);
    if (crc != t->crc) hang();

    volatile install_box_t *box = (volatile install_box_t *)INSTALL_MAILBOX;
    box->app_addr = APP_ADDR;    box->app_size = t->p[1].size;
    box->loader_addr = LOADER_ADDR; box->loader_size = t->p[2].size;
    box->dry_run = 0; box->step = 0; box->error = 0;
    box->magic = INSTALL_MAGIC;                                  /* last: it says the rest is there */

    /* Hand over as jump_to_image() in src/common/system.c does: the install program expects
     * SysTick and interrupts as a freshly started image has them (HAL_Delay needs both). */
    __asm volatile("cpsid i");
    SysTick->CTRL = 0;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    for (int i = 0; i < 8; i++) { NVIC->ICER[i] = 0xFFFFFFFFu; NVIC->ICPR[i] = 0xFFFFFFFFu; }
    SCB->VTOR = INSTALL_ADDR;
    __DSB(); __ISB();
    uint32_t sp = *(volatile uint32_t *)INSTALL_ADDR, pc = *(volatile uint32_t *)(INSTALL_ADDR + 4);
    __asm volatile("msr msp, %0\n\tdsb\n\tisb\n\tcpsie i\n\tbx %1" :: "r"(sp), "r"(pc) : "memory");
    for (;;) { }
}

/* Everything that is not a fault: stop SysTick (the boot code's may still be running before the
 * cpsid at the top) and return. Faults stop feeding the watchdog. */
static void quiet(void) { SysTick->CTRL = 0; }

__attribute__((section(".isr_vector"), used))
static const void *const vectors[16] = {
    (void *)0x20020000u, (void *)stub_reset,
    (void *)hang, (void *)hang, (void *)hang, (void *)hang, (void *)hang,   /* NMI, Hard, Mem, Bus, Usage */
    0, 0, 0, 0,
    (void *)quiet, (void *)quiet, 0,                                        /* SVCall, DebugMon */
    (void *)quiet, (void *)quiet                                            /* PendSV, SysTick */
};
