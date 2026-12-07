/* clock.c — see clock.h. From bringup/main.c, where it was proven on this board. */
#include "clock.h"
#include "stm32f2xx.h"

bool clock_init(void) {
    bool hse_ok = false;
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
    return hse_ok;
}

void clock_reset(void) {
    RCC->CR |= RCC_CR_HSION;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    RCC->CFGR = 0;                               /* the internal RC; every divider /1 */
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) {}
    RCC->CR &= ~(RCC_CR_PLLON | RCC_CR_HSEON);
    while (RCC->CR & RCC_CR_PLLRDY) {}
    RCC->PLLCFGR = 0x24003010u;                  /* its reset value */
    FLASH->ACR = 0;                              /* no wait states, caches off: the reset bits need them off */
    FLASH->ACR = FLASH_ACR_ICRST | FLASH_ACR_DCRST;   /* reset the caches */
    FLASH->ACR = 0;                              /* release the reset bits */
    SystemCoreClock = 16000000;
}
