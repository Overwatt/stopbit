/* src/installer/crc32.h against zlib's CRC-32 (values computed with Python's zlib.crc32: b"123456789" -> 0xCBF43926, bytes(4) -> 0x2144DF1C). */
#include <stdio.h>
#include <string.h>
#include "crc32.h"
int main(void)
{
    static const unsigned char z[10];
    if (crc32_update(0, (const uint8_t *)"123456789", 9) != 0xCBF43926u) { puts("FAIL check value"); return 1; }
    if (crc32_update(0, (const uint8_t *)"", 0) != 0) { puts("FAIL empty"); return 1; }
    if (crc32_update(0, z, 4) != 0x2144DF1Cu) { puts("FAIL zeros"); return 1; }
    uint32_t c = crc32_update(0, (const uint8_t *)"12345", 5);       /* chunked equals whole */
    c = crc32_update(c, (const uint8_t *)"6789", 4);
    if (c != 0xCBF43926u) { puts("FAIL chunked"); return 1; }
    puts("ok");
    return 0;
}
