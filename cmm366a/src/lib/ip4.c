/* From Overwatt/stopbit (Apache-2.0). */
#include "ip4.h"
#include <stdio.h>
#include <string.h>

bool ip4_parse(const char *s, uint32_t *out)
{
    uint8_t b[4];
    for (int i = 0; i < 4; i++) {
        uint32_t v = 0;
        int n = 0;
        while (*s >= '0' && *s <= '9' && n < 4) { v = v * 10 + (uint32_t)(*s++ - '0'); n++; }
        if (n == 0 || n > 3 || v > 255) return false;
        b[i] = (uint8_t)v;
        if (i < 3 && *s++ != '.') return false;
    }
    if (*s) return false;
    memcpy(out, b, 4);
    return true;
}

void ip4_fmt(uint32_t ip, char out[16])
{
    uint8_t b[4];
    memcpy(b, &ip, 4);
    snprintf(out, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}
