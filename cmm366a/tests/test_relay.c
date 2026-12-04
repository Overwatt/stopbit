/* tests/test_relay.c — the relay's rules: off and refusing at start, ON and OFF, what is
 * ignored, control off releasing it. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "relay.h"

static int cmd(relay_t *r, const char *s, bool retained) { return relay_command(r, (const uint8_t *)s, strlen(s), retained); }

static void test_start(void)
{
    relay_t r;
    memset(&r, 0, sizeof r);                          /* as main has it at every start */
    assert(!r.control && !r.on);
    assert(relay_set(&r, true) == RELAY_REFUSED && !r.on && r.refused == 1);
    assert(cmd(&r, "ON", false) == RELAY_REFUSED && !r.on && r.refused == 2);
    assert(cmd(&r, "ON", true) == RELAY_IGNORED && cmd(&r, "on", false) == RELAY_IGNORED && r.refused == 2);
    assert(r.switches == 0);
}

static void test_switch(void)
{
    relay_t r;
    memset(&r, 0, sizeof r);
    relay_control(&r, true);
    assert(r.control && !r.on);                       /* control on: still off until told */
    assert(cmd(&r, "ON", false) == RELAY_DONE && r.on && r.switches == 1);
    assert(cmd(&r, "ON", false) == RELAY_DONE && r.on && r.switches == 1);   /* no change: not counted */
    assert(cmd(&r, "OFF", false) == RELAY_DONE && !r.on && r.switches == 2);
    assert(relay_set(&r, true) == RELAY_DONE && r.on && r.switches == 3);
    assert(relay_set(&r, false) == RELAY_DONE && !r.on && r.switches == 4 && r.refused == 0);
}

static void test_ignored(void)
{
    relay_t r;
    memset(&r, 0, sizeof r);
    relay_control(&r, true);
    relay_set(&r, true);
    static const char *const odd[] = {"on", "On", "off", "ON ", " ON", "OFF\n", "1", "0", "true", "", "OF", "OFFF", "TOGGLE"};
    for (size_t i = 0; i < sizeof odd / sizeof odd[0]; i++) assert(cmd(&r, odd[i], false) == RELAY_IGNORED && r.on);
    assert(cmd(&r, "OFF", true) == RELAY_IGNORED && r.on);        /* retained: a stored command */
    assert(relay_command(&r, NULL, 0, false) == RELAY_IGNORED && r.on);
    assert(r.switches == 1 && r.refused == 0);                    /* ignored: nothing counted */
}

static void test_control_off(void)
{
    relay_t r;
    memset(&r, 0, sizeof r);
    relay_control(&r, true);
    relay_set(&r, true);
    relay_control(&r, false);
    assert(!r.control && !r.on);                      /* released */
    assert(cmd(&r, "ON", false) == RELAY_REFUSED && !r.on);
    relay_control(&r, true);
    assert(r.control && !r.on);                       /* on again: still released */
}

static void test_text(void)
{
    assert(!strcmp(relay_result_text(RELAY_DONE), "done") && !strcmp(relay_result_text(RELAY_IGNORED), "ignored"));
    assert(!strcmp(relay_result_text(RELAY_REFUSED), "refused") && !strcmp(relay_result_text(7), "?"));
}

int main(void)
{
    test_start(); test_switch(); test_ignored(); test_control_off(); test_text();
    puts("OK");
    return 0;
}
