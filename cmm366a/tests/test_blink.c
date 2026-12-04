/* Host test for blink (src/app/blink.c): one visible flash per event, events that come too fast
 * merged, safe across the millisecond counter's wrap. */
#include "blink.h"
#include <assert.h>
#include <stdio.h>

/* Step from t0 to t1 (1 ms at a time) with the count fixed; return how many ms the LED was lit. */
static uint32_t lit_ms(blink_t *b, uint32_t count, uint32_t t0, uint32_t t1)
{
    uint32_t n = 0;
    for (uint32_t t = t0; t != t1; t++) n += blink_update(b, count, t);
    return n;
}

/* Count the flashes (off-to-on edges) from t0 to t1, with the count fixed. */
static int flashes(blink_t *b, uint32_t count, uint32_t t0, uint32_t t1, bool was)
{
    int n = 0;
    for (uint32_t t = t0; t != t1; t++) {
        bool on = blink_update(b, count, t);
        if (on && !was) n++;
        was = on;
    }
    return n;
}

int main(void)
{
    blink_t b;

    /* No events: never lit, also when the first count isn't 0 (it is only a starting point). */
    blink_init(&b, 1234);
    assert(lit_ms(&b, 1234, 0, 1000) == 0);

    /* One event: lit for BLINK_ON_MS, then off. */
    blink_init(&b, 0);
    assert(blink_update(&b, 1, 100));
    assert(lit_ms(&b, 1, 101, 100 + BLINK_ON_MS) == BLINK_ON_MS - 1);
    assert(!blink_update(&b, 1, 100 + BLINK_ON_MS));
    assert(lit_ms(&b, 1, 100 + BLINK_ON_MS, 2000) == 0);

    /* Two events close together: two separate flashes, with a gap of at least BLINK_GAP_MS. */
    blink_init(&b, 0);
    assert(blink_update(&b, 1, 0));
    assert(blink_update(&b, 2, 10));                        /* still the first flash */
    int n = flashes(&b, 2, 11, 1000, true);
    assert(n == 1);                                         /* the second, after the gap */
    blink_init(&b, 0);
    (void)blink_update(&b, 1, 0);
    (void)blink_update(&b, 2, 10);
    uint32_t t = 11;
    while (blink_update(&b, 2, t)) t++;                     /* first flash ends */
    uint32_t off = t;
    while (!blink_update(&b, 2, t)) t++;                    /* second starts */
    assert(t - off >= BLINK_GAP_MS);

    /* Many events during one flash (the count jumps by 5): merged into one more flash. */
    blink_init(&b, 0);
    (void)blink_update(&b, 1, 0);
    (void)blink_update(&b, 6, 5);
    assert(flashes(&b, 6, 6, 2000, true) == 1);

    /* An event every 20 ms for 2 s (faster than a flash and a gap): it keeps blinking, on about
     * half the time, never lit steady. */
    blink_init(&b, 0);
    uint32_t count = 0, lit = 0, run = 0, longest = 0;
    for (uint32_t ms = 0; ms < 2000; ms++) {
        if (ms % 20 == 0) count++;
        bool on = blink_update(&b, count, ms);
        lit += on;
        run = on ? run + 1 : 0;
        if (run > longest) longest = run;
    }
    assert(longest == BLINK_ON_MS);
    assert(lit > 800 && lit < 1200);

    /* Across the wrap of the millisecond counter. */
    blink_init(&b, 0);
    uint32_t w = 0xFFFFFFFFu - 10;
    assert(blink_update(&b, 1, w));
    assert(lit_ms(&b, 1, w + 1, w + BLINK_ON_MS) == BLINK_ON_MS - 1);
    assert(!blink_update(&b, 1, w + BLINK_ON_MS));

    /* The count wrapping (a uint32_t counter) is still an event. */
    blink_init(&b, 0xFFFFFFFFu);
    assert(blink_update(&b, 0, 50));

    puts("blink: ok");
    return 0;
}
