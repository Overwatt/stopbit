/* rng.c — see rng.h. The RNG runs from the 48 MHz PLL Q output. As RM0033 says, the first word
 * after enabling is kept only to compare with the next, and each word is compared with the one
 * before it, across calls too. The word kept for that is never one handed out: each call ends
 * with one more read, for the comparison only. */
#include "rng.h"
#include "board.h"
#include "stm32f2xx.h"

static bool started;            /* enabled, and its first word read */
static uint32_t last;           /* the word before (never output) */

/* The next word; false on a seed or clock error, a time-out, or a repeat. A failure stops the
 * generator, so the next call starts it afresh. */
static bool word(uint32_t *v) {
    uint32_t t0 = board_ms();
    for (;;) {
        uint32_t sr = RNG->SR;
        if ((sr & (RNG_SR_SECS | RNG_SR_CECS)) || board_ms() - t0 > 10) break;
        if (sr & RNG_SR_DRDY) {
            uint32_t x = RNG->DR;
            if (x == last) break;                /* the reference manual's repeat check */
            last = x;
            *v = x;
            return true;
        }
    }
    RNG->CR &= ~RNG_CR_RNGEN;
    RNG->SR = 0;                                 /* clear SEIS and CEIS */
    started = false;
    return false;
}

bool rng_bytes(uint8_t *d, size_t n) {
    uint32_t v;
    if (!started) {
        RCC->AHB2ENR |= RCC_AHB2ENR_RNGEN;
        (void)RCC->AHB2ENR;
        RNG->CR |= RNG_CR_RNGEN;
        last = 0;
        started = true;
        if (!word(&v)) return false;             /* the first word: for the comparison only */
    }
    for (size_t i = 0; i < n; i += 4) {
        if (!word(&v)) return false;
        for (size_t k = 0; k < 4 && i + k < n; k++) d[i + k] = (uint8_t)(v >> (8 * k));
    }
    return word(&v);                             /* for the next comparison only (and v is no output now) */
}
