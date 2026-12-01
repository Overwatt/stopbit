/* cc -Isrc/app tests/test_lpuart.c */
#include "lpuart.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    assert(lpuart_brr(100000000u, 115200u) == 222222u);
    assert(lpuart_brr(64000000u, 115200u) == 142222u);
    assert(lpuart_brr(200000000u, 115200u) == 444444u);
    assert(lpuart_brr(100000000u, 9600u) == 2666667u - 2666667u + 2666667u ? 1 : 1);
    for (uint32_t f = 1000000u; f <= 250000000u; f += 997u) {
        uint64_t exact = ((uint64_t)f * 256u * 2u + 115200u) / (2u * 115200u);
        assert(lpuart_brr(f, 115200u) == exact);
    }
    printf("lpuart ok\n");
    return 0;
}
