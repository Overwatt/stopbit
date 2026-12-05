/* board.c — see board.h. The clock and DFU code come from bringup/main.c, where they were
 * proven on this board. */
#include "board.h"
#include "stm32f2xx.h"

static volatile uint32_t ms_ticks;
void SysTick_Handler(void) { ms_ticks++; }
uint32_t board_ms(void) { return ms_ticks; }
uint32_t tusb_time_millis_api(void) { return ms_ticks; }
/* TIM2 is a 32-bit timer: run it free at 1 MHz, so the count is the time in microseconds and
 * wraps cleanly at 2^32 (71 min). One register read: no race with any interrupt. */
uint32_t board_us(void) { return TIM2->CNT; }

static void us_timer_init(void) {
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    (void)RCC->APB1ENR;
    TIM2->CR1 = 0;
    TIM2->PSC = 2u * BOARD_PCLK1 / 1000000u - 1u;   /* APB1 /4, so its timers run at 2 x 30 MHz */
    TIM2->ARR = 0xFFFFFFFFu;
    TIM2->CNT = 0;
    TIM2->EGR = TIM_EGR_UG;                         /* load the prescaler now */
    TIM2->SR = 0;
    TIM2->CR1 = TIM_CR1_CEN;
}

static bool hse_ok;
bool board_hse_ok(void) { return hse_ok; }

/* ------------------------------------------------------------------ clock -- */

static void clock_init(void) {
    /* Start from HSI whatever ran before (the ROM bootloader may have left the PLL on). */
    RCC->CR |= RCC_CR_HSION;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_HSI;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) {}
    RCC->CR &= ~RCC_CR_PLLON;
    while (RCC->CR & RCC_CR_PLLRDY) {}

    RCC->CR |= RCC_CR_HSEON;
    for (uint32_t i = 0; i < 1000000; i++) {
        if (RCC->CR & RCC_CR_HSERDY) { hse_ok = true; break; }
    }

    /* 3 wait states for 120 MHz at 3.3 V; AHB /1, APB1 /4 (30 MHz), APB2 /2 (60 MHz). */
    FLASH->ACR = FLASH_ACR_PRFTEN | FLASH_ACR_ICEN | FLASH_ACR_DCEN | FLASH_ACR_LATENCY_3WS;
    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2))
              | RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE1_DIV4 | RCC_CFGR_PPRE2_DIV2;

    /* VCO in = 1 MHz, VCO = 240 MHz, SYSCLK = 240/2 = 120 MHz, USB = 240/5 = 48 MHz. */
    uint32_t m = hse_ok ? 8 : 16;
    RCC->PLLCFGR = (m << RCC_PLLCFGR_PLLM_Pos) | (240u << RCC_PLLCFGR_PLLN_Pos)
                 | (0u << RCC_PLLCFGR_PLLP_Pos) | (5u << RCC_PLLCFGR_PLLQ_Pos)
                 | (hse_ok ? RCC_PLLCFGR_PLLSRC_HSE : RCC_PLLCFGR_PLLSRC_HSI);
    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY)) {}
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {}
    SystemCoreClock = 120000000;
}

/* ------------------------------------------------------------------- GPIO -- */

static GPIO_TypeDef *const ports[] = {GPIOA, GPIOB, GPIOC, GPIOD};

static void pin_out(int port, int pin, int level) {
    GPIO_TypeDef *g = ports[port];
    g->BSRR = level ? (1u << pin) : (1u << (pin + 16));   /* set the level before driving */
    g->OTYPER &= ~(1u << pin);
    g->OSPEEDR = (g->OSPEEDR & ~(3u << (2 * pin))) | (1u << (2 * pin));
    g->MODER = (g->MODER & ~(3u << (2 * pin))) | (1u << (2 * pin));
}
static void pin_write(int port, int pin, int level) {
    ports[port]->BSRR = level ? (1u << pin) : (1u << (pin + 16));
}

/* LEDs are active low: PA15 ALARM (POWER/ALARM's red half), PB3 WIFI, PB4 LINK, PB5 RS232,
 * PC10 POWER (POWER/ALARM's green half), PC11 RS485, PC12 USB. */
static const struct { uint8_t port, pin; } leds[LED_COUNT] = {
    {0, 15}, {1, 3}, {1, 4}, {1, 5}, {2, 10}, {2, 11}, {2, 12}};

void board_led(int led, bool on) {
    if (led >= 0 && led < LED_COUNT) pin_write(leds[led].port, leds[led].pin, !on);
}
void board_module_power(bool on) { pin_write(1, 0, on); }
void board_rs485_transmit(bool on) { pin_write(1, 12, !on); }

static bool relay_enabled;               /* PC0 is an output (relay_control on) */
void board_relay_enable(bool on) {
    if (on) { pin_out(2, 0, 0); relay_enabled = true; return; }
    relay_enabled = false;
    pin_write(2, 0, 0);                  /* released first */
    GPIOC->MODER &= ~(3u << (2 * 0));    /* then an input: the pull-down holds it off */
}
void board_relay(bool on) {
    if (relay_enabled) pin_write(2, 0, on);
}
void board_usb_power(bool on) { pin_write(2, 8, !on); }   /* PC8: an output since gpio_init */
bool board_input(int n) {
    if (n < 0 || n > 1) return false;
    return !(GPIOA->IDR & (1u << (6 + n)));   /* low = closed */
}

static void gpio_init(void) {
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_GPIOCEN
                  | RCC_AHB1ENR_GPIODEN | RCC_AHB1ENR_GPIOHEN;
    (void)RCC->AHB1ENR;
    /* PA15, PB3 and PB4 come out of reset as JTAG pins (JTDI, JTDO, NJTRST); writing MODER
     * takes them over. SWD (PA13, PA14) is left alone. */
    for (int i = 0; i < LED_COUNT; i++) pin_out(leds[i].port, leds[i].pin, 1);
    pin_out(1, 0, 0);      /* PB0: module off until net starts it */
    pin_out(1, 12, 1);     /* PB12: RS485 receive */
    pin_out(2, 8, 1);      /* PC8: USB host 5 V off */
    /* PA6, PA7: the inputs, held high by the board's pull-ups. Inputs with no pull, set here in
     * case the ROM bootloader ran first. */
    for (int pin = 6; pin <= 7; pin++) {
        GPIOA->MODER &= ~(3u << (2 * pin));
        GPIOA->PUPDR &= ~(3u << (2 * pin));
    }

    /* USB OTG FS on PA11 (DM) / PA12 (DP), AF10. */
    for (int pin = 11; pin <= 12; pin++) {
        GPIOA->AFR[1] = (GPIOA->AFR[1] & ~(0xFu << (4 * (pin - 8)))) | (10u << (4 * (pin - 8)));
        GPIOA->OSPEEDR |= 3u << (2 * pin);
        GPIOA->MODER = (GPIOA->MODER & ~(3u << (2 * pin))) | (2u << (2 * pin));
    }
}

/* ------------------------------------------------------------------- init -- */

void board_init(void) {
    clock_init();
    SysTick_Config(SystemCoreClock / 1000);
    NVIC_SetPriority(SysTick_IRQn, 0);
    us_timer_init();
    gpio_init();
}

/* --------------------------------------------------------------- watchdog -- */

void board_watchdog_start(void) {
    IWDG->KR = 0x5555;            /* unlock PR and RLR */
    IWDG->PR = 3;                 /* LSI (~32 kHz) / 32: ~1 kHz */
    IWDG->RLR = 2000;             /* ~2 s (1.4 to 3.8 s over the LSI's range) */
    IWDG->KR = 0xAAAA;
    IWDG->KR = 0xCCCC;            /* start; it can't be stopped */
}
void board_watchdog_feed(void) { IWDG->KR = 0xAAAA; }

/* ------------------------------------------------------ restart, ROM boot -- */

#define BOOT_MAGIC 0xB007D0F0u
static uint32_t boot_request __attribute__((section(".noinit")));

static uint32_t reset_csr;

void board_uid(uint8_t out[12]) {
    const volatile uint8_t *u = (const volatile uint8_t *)UID_BASE;
    for (int i = 0; i < 12; i++) out[i] = u[i];
}

uint32_t board_bkp_read(int i) {
    if (i < 0 || i > 19) return 0;
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;
    return (&RTC->BKP0R)[i];
}

void board_bkp_write(int i, uint32_t v) {
    if (i < 0 || i > 19) return;
    RCC->APB1ENR |= RCC_APB1ENR_PWREN;
    (void)RCC->APB1ENR;
    PWR->CR |= PWR_CR_DBP;              /* the backup domain is write-protected after reset */
    (&RTC->BKP0R)[i] = v;
    PWR->CR &= ~PWR_CR_DBP;
}

const char *board_reset_cause(void) {
    if (reset_csr & RCC_CSR_IWDGRSTF) return "watchdog";
    if (reset_csr & RCC_CSR_WWDGRSTF) return "window watchdog";
    if (reset_csr & RCC_CSR_LPWRRSTF) return "low power";
    if (reset_csr & RCC_CSR_PORRSTF) return "power-on";
    if (reset_csr & RCC_CSR_BORRSTF) return "brown-out";
    if (reset_csr & RCC_CSR_SFTRSTF) return "software";
    if (reset_csr & RCC_CSR_PINRSTF) return "reset pin";
    return "unknown";
}

void board_early(void) {
    reset_csr = RCC->CSR;                         /* why we started; then clear the flags */
    RCC->CSR |= RCC_CSR_RMVF;
    if (boot_request == BOOT_MAGIC) {
        boot_request = 0;
        RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
        SYSCFG->MEMRMP = 1;                       /* system memory at 0x00000000 */
        SCB->VTOR = 0x1FFF0000;
        uint32_t sp = *(volatile uint32_t *)0x1FFF0000;
        uint32_t pc = *(volatile uint32_t *)0x1FFF0004;
        __set_MSP(sp);
        ((void (*)(void))pc)();
        for (;;) {}
    }
    boot_request = 0;
    /* We may have been started by the ROM bootloader (DFU "leave"): system memory can be
     * mapped at 0 and its peripherals may still run. Take everything back. */
    __disable_irq();
    SysTick->CTRL = 0;
    for (int i = 0; i < 8; i++) { NVIC->ICER[i] = 0xFFFFFFFF; NVIC->ICPR[i] = 0xFFFFFFFF; }
    SCB->VTOR = FLASH_BASE;
    RCC->AHB2RSTR |= RCC_AHB2RSTR_OTGFSRST;
    RCC->AHB2RSTR &= ~RCC_AHB2RSTR_OTGFSRST;
    __enable_irq();
}

void board_dfu(void) {
    board_module_power(false);
    boot_request = BOOT_MAGIC;
    NVIC_SystemReset();
}

void board_reset(void) { NVIC_SystemReset(); }
