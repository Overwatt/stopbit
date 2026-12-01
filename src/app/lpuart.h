/* lpuart.h — The LPUART's baud-rate register: BRR = 256 x f / baud, rounded, in 32-bit maths. */
#ifndef LPUART_H
#define LPUART_H
#include <stdint.h>

#define LPUART_BRR_MIN 0x300u
#define LPUART_BRR_MAX 0xFFFFFu

static inline uint32_t lpuart_brr(uint32_t f, uint32_t baud)
{
    return (f / baud) * 256u + (((f % baud) * 256u + baud / 2) / baud);
}
#endif
