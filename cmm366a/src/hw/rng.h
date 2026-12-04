/* rng.h — the STM32F2's hardware random number generator, for salts and made-up passwords. */
#ifndef RNG_H
#define RNG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* False if the generator reported a seed or clock error, gave no word within 10 ms, or repeated
 * a word (the bytes are then not to be used; the next call restarts it). */
bool rng_bytes(uint8_t *d, size_t n);

#endif
