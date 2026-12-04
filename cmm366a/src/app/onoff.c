/* onoff.c — see onoff.h. Pure C; tests/test_onoff.c. */
#include "onoff.h"
#include <string.h>

bool onoff_parse(const uint8_t *p, size_t n, bool retained, bool *on)
{
    bool is_on = n == 2 && !memcmp(p, "ON", 2), is_off = n == 3 && !memcmp(p, "OFF", 3);
    if (retained || (!is_on && !is_off)) return false;
    *on = is_on;
    return true;
}
