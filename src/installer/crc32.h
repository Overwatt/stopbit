/* crc32.h: standard CRC-32 (zlib's: reflected, 0xEDB88320, init and final xor 0xFFFFFFFF), bitwise.
 * No tables (the stub runs from 4 KB of flash with no data) and no HAL. Chain calls by passing the
 * previous result as crc; start from 0. */
#ifndef CRC32_H
#define CRC32_H
#include <stdint.h>
#include <stddef.h>

static inline uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
#endif
