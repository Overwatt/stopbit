/* blink.c — see blink.h. */
#include "blink.h"

enum { DARK, LIT, GAP };

void blink_init(blink_t *b, uint32_t count)
{
    b->seen = count;
    b->end = 0;
    b->phase = DARK;
    b->pending = false;
}

bool blink_update(blink_t *b, uint32_t count, uint32_t now_ms)
{
    if (count != b->seen) {
        b->seen = count;
        b->pending = true;
    }
    if (b->phase != DARK && (int32_t)(now_ms - b->end) >= 0) {
        if (b->phase == LIT) {
            b->phase = GAP;
            b->end = now_ms + BLINK_GAP_MS;
        } else {
            b->phase = DARK;
        }
    }
    if (b->phase == DARK && b->pending) {
        b->pending = false;
        b->phase = LIT;
        b->end = now_ms + BLINK_ON_MS;
    }
    return b->phase == LIT;
}
