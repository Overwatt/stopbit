/* tests/test_inputs.c — the inputs' rules: their use, the debounce, active or not. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "inputs.h"

static void sample(inputs_t *s, bool a, bool b, uint32_t now)
{
    const bool c[INPUTS] = {a, b};
    inputs_sample(s, c, now);
}

static void test_zeroed(void)
{
    inputs_t s; memset(&s, 0, sizeof s);
    assert(s.in[0].use == INPUT_OFF && s.in[1].use == INPUT_OFF);
    assert(!inputs_active(&s, 0) && !inputs_active(&s, 1));
    sample(&s, true, false, 5);
    assert(s.in[0].closed && !s.in[1].closed);              /* the first sample, as it is */
    assert(!inputs_active(&s, 0) && !inputs_active(&s, 1)); /* off: never active */
}

static void test_use(void)
{
    inputs_t s; memset(&s, 0, sizeof s);
    sample(&s, true, false, 0);
    inputs_use(&s, 0, INPUT_CLOSED); inputs_use(&s, 1, INPUT_CLOSED);
    assert(inputs_active(&s, 0) && !inputs_active(&s, 1));
    inputs_use(&s, 0, INPUT_OPEN); inputs_use(&s, 1, INPUT_OPEN);
    assert(!inputs_active(&s, 0) && inputs_active(&s, 1));
    inputs_use(&s, 1, 7);                                   /* no such use: off */
    assert(s.in[1].use == INPUT_OFF && !inputs_active(&s, 1));
    inputs_use(&s, 2, INPUT_CLOSED); inputs_use(&s, -1, INPUT_CLOSED);   /* no such input: nothing */
    assert(s.in[0].use == INPUT_OPEN && s.in[1].use == INPUT_OFF);
    assert(!inputs_active(&s, 2) && !inputs_active(&s, -1));
    assert(!strcmp(inputs_use_text(INPUT_OFF), "off") && !strcmp(inputs_use_text(INPUT_CLOSED), "closed"));
    assert(!strcmp(inputs_use_text(INPUT_OPEN), "open") && !strcmp(inputs_use_text(9), "off"));
}

static void test_debounce(void)
{
    inputs_t s; memset(&s, 0, sizeof s);
    const uint32_t t = 0xFFFFFFC0u;                         /* across the wrap of board_ms */
    sample(&s, false, false, t);
    /* input 1 closes at t + 10: still open until it has held 100 ms, then closed */
    for (uint32_t k = 10; k < 110; k++) { sample(&s, true, false, t + k); assert(!s.in[0].closed); }
    sample(&s, true, false, t + 110);
    assert(s.in[0].closed && !s.in[1].closed);
    /* a 50 ms blip open: ignored */
    for (uint32_t k = 200; k < 250; k++) sample(&s, false, false, t + k);
    for (uint32_t k = 250; k < 600; k++) { sample(&s, true, false, t + k); assert(s.in[0].closed); }
    /* it opens: open 100 ms later */
    for (uint32_t k = 1000; k < 1100; k++) { sample(&s, false, false, t + k); assert(s.in[0].closed); }
    sample(&s, false, false, t + 1100);
    assert(!s.in[0].closed);
    /* the bounce seen on the board (INPUT2): closed 52 ms, open 5 ms, then closed: one change,
       100 ms after the last edge; input 1 unaffected */
    for (uint32_t k = 2000; k < 2052; k++) { sample(&s, false, true, t + k); assert(!s.in[1].closed); }
    for (uint32_t k = 2052; k < 2057; k++) { sample(&s, false, false, t + k); assert(!s.in[1].closed); }
    for (uint32_t k = 2057; k < 2157; k++) { sample(&s, false, true, t + k); assert(!s.in[1].closed); }
    sample(&s, false, true, t + 2157);
    assert(s.in[1].closed && !s.in[0].closed);
    /* sparse samples (a slow pass): the level counts at the first sample 100 ms or more after
       its edge */
    sample(&s, false, false, t + 3000);
    sample(&s, false, false, t + 3099); assert(s.in[1].closed);
    sample(&s, false, false, t + 3400); assert(!s.in[1].closed);
}

int main(void)
{
    test_zeroed(); test_use(); test_debounce();
    puts("OK");
    return 0;
}
