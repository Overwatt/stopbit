/* relay.c — see relay.h. Pure C; tests/test_relay.c. */
#include "relay.h"
#include "onoff.h"

void relay_control(relay_t *r, bool control)
{
    r->control = control;
    if (!control) r->on = false;
}

int relay_set(relay_t *r, bool on)
{
    if (!r->control) { r->refused++; return RELAY_REFUSED; }
    if (r->on != on) r->switches++;
    r->on = on;
    return RELAY_DONE;
}

int relay_command(relay_t *r, const uint8_t *payload, size_t n, bool retained)
{
    bool on;
    if (!onoff_parse(payload, n, retained, &on)) return RELAY_IGNORED;
    return relay_set(r, on);
}

const char *relay_result_text(int result)
{
    return result == RELAY_DONE ? "done" : result == RELAY_IGNORED ? "ignored" : result == RELAY_REFUSED ? "refused" : "?";
}
