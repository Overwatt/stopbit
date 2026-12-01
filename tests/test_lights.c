/* The case lights: pin polarity and the link light.
 *   cc -Isrc/common -Isrc/app tests/test_lights.c src/app/linklight.c */
#include "led.h"
#include "linklight.h"
#include <assert.h>
#include <stdio.h>

#define PIN 0x0010u

/* How many times the light went off in `ms`, stepping every 1 ms. */
static uint32_t T;
static int dips(linklight_t *s, uint32_t ms, bool link, uint32_t *frames, uint32_t per_ms)
{
    int n = 0;
    bool was = true;
    for (uint32_t i = 0; i < ms; i++, T++) {
        *frames += per_ms;
        bool on = linklight_step(s, T, link, *frames);
        if (was && !on) n++;
        was = on;
    }
    return n;
}

int main(void)
{
    /* Polarity: active-high drives the pin high to light; active-low drives it low. */
    assert(led_bsrr(PIN, true, false) == PIN);
    assert(led_bsrr(PIN, false, false) == (PIN << 16));
    assert(led_bsrr(PIN, true, true) == (PIN << 16));
    assert(led_bsrr(PIN, false, true) == PIN);

    /* No link: dark, whatever the frames do. */
    linklight_t s = { 0 };
    uint32_t f = 0;
    T = 5000;
    assert(!linklight_step(&s, T, false, f));
    f += 10;
    assert(!linklight_step(&s, T + 1, false, f));

    /* A link with nothing moving: steady on. */
    T = 6000;
    assert(dips(&s, 2000, true, &f, 0) == 0);
    assert(linklight_step(&s, T, true, f));

    /* One frame: a single off-flicker of about 30 ms, then on again. */
    f++;
    assert(!linklight_step(&s, T, true, f));
    assert(!linklight_step(&s, T + 29, true, f));
    assert(linklight_step(&s, T + 30, true, f));
    T += 1000;

    /* Constant traffic: at most four flickers a second, and the light is on most of the time. */
    int n = dips(&s, 10000, true, &f, 1);
    assert(n >= 20 && n <= 40);
    uint32_t on_ms = 0;
    for (int i = 0; i < 1000; i++, T++) { f++; on_ms += linklight_step(&s, T, true, f); }
    assert(on_ms >= 800);

    /* A burst of frames inside one flicker is one flicker. */
    T += 1000;
    f += 0;
    linklight_step(&s, T, true, f);
    int m = 0;
    bool was = true;
    for (int i = 0; i < 20; i++) { f += 5; bool on = linklight_step(&s, T + i, true, f); if (was && !on) m++; was = on; }
    assert(m == 1);

    /* The link drops: dark at once; when it returns, on without a flicker for the frames in between. */
    f += 100;
    assert(!linklight_step(&s, T + 100, false, f));
    assert(linklight_step(&s, T + 200, true, f));

    /* The clock wraps. */
    linklight_t w = { 0 };
    uint32_t g = 0;
    T = 0xFFFFFFFFu - 500u;
    assert(dips(&w, 1000, true, &g, 1) >= 3);

    printf("lights ok\n");
    return 0;
}
