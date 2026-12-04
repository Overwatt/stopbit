/* wipe.h — clear memory that held a secret. The stores go through a volatile pointer, so the
 * compiler can't drop them as dead (as it may a memset of a local about to go out of scope). */
#ifndef WIPE_H
#define WIPE_H
#include <stddef.h>
#include <stdint.h>

static inline void wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) *v++ = 0;
}

#endif
