/* tests/test_onoff.c — the rule for a switch command from MQTT: exactly ON or OFF, never a
 * retained one. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "onoff.h"

static bool parse(const char *s, bool retained, bool *on) { return onoff_parse((const uint8_t *)s, strlen(s), retained, on); }

static void test_on_off(void)
{
    bool on = false;
    assert(parse("ON", false, &on) && on);
    assert(parse("OFF", false, &on) && !on);
    assert(parse("ON", false, &on) && on);
}

static void test_retained(void)
{
    bool on = true;
    assert(!parse("OFF", true, &on) && on);          /* a stored command: never acted on, *on unchanged */
    on = false;
    assert(!parse("ON", true, &on) && !on);
}

static void test_others(void)
{
    static const char *const odd[] = {"on", "On", "oN", "off", "Off", "ON ", " ON", "OFF\n", "ONN", "OF", "OFFF",
                                      "O", "1", "0", "true", "TOGGLE"};
    bool on = true;
    for (size_t i = 0; i < sizeof odd / sizeof odd[0]; i++) assert(!parse(odd[i], false, &on) && on);
    assert(!parse("", false, &on) && on);                          /* empty */
    assert(!onoff_parse(NULL, 0, false, &on) && on);              /* empty, no buffer */
    /* the length counts, not a NUL: "ON" and a NUL is 3 bytes, the first 2 of "OFF" are not "OFF" */
    static const uint8_t on_nul[] = {'O', 'N', 0}, off[] = {'O', 'F', 'F'};
    assert(!onoff_parse(on_nul, 3, false, &on) && on);
    assert(!onoff_parse(off, 2, false, &on) && on);
    assert(onoff_parse(off, 3, false, &on) && !on);
    assert(onoff_parse(on_nul, 2, false, &on) && on);
}

int main(void)
{
    test_on_off(); test_retained(); test_others();
    puts("OK");
    return 0;
}
