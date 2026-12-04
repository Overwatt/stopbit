/* relay.h — the CMM's relay (PC0) as a switch: the rules, not the pin. With control off (the
 * relay_control setting) the relay is never on and every command is refused. With it on, the
 * page and the console set it, and MQTT sends exactly "ON" or "OFF", never a retained one (a
 * stored message would switch it on after every reconnect). main drives the pin from `on`
 * after each call; it alone does (tests/host.sh). A zeroed relay_t is control off and the relay
 * off: as at every start, the state is never saved. Pure C; tests/test_relay.c. */
#ifndef RELAY_H
#define RELAY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { RELAY_DONE, RELAY_IGNORED, RELAY_REFUSED };
typedef struct {
    bool     control, on;
    uint32_t switches;                   /* real changes of `on` */
    uint32_t refused;                    /* commands while control was off */
} relay_t;

/* The setting into effect; off also releases the relay. */
void relay_control(relay_t *r, bool control);
/* The page and the console: REFUSED while control is off, else DONE. */
int  relay_set(relay_t *r, bool on);
/* An MQTT command: retained, or anything but exactly "ON" or "OFF" (onoff_parse): IGNORED
 * (nothing counted); control off: REFUSED; else as relay_set. */
int  relay_command(relay_t *r, const uint8_t *payload, size_t n, bool retained);
const char *relay_result_text(int result);   /* "done", "ignored", "refused" */

#endif
