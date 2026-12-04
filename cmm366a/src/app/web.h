/* web.h — the settings page and its API over the module's HTTP server: ties http (parsing and
 * routing) to net (the clients), and answers with the settings, the gateway's and MQTT's state
 * and the password check. One request per connection. */
#ifndef WEB_H
#define WEB_H
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "ha.h"
#include "mqtt.h"
#include "net.h"
#include "poll.h"
#include "relay.h"
#include "inputs.h"

#define WEB_CLIENTS 4            /* at once; a 5th is closed */

/* cfg: the settings in effect, changed in place after a good POST and saved; changed() then
 * applies them live (gateway, the controller's line, MQTT, the relay's control, the USB
 * power). mq, pl, ha, relay, inputs: read for the status. relay_switch: POST /api/relay's
 * switch (main's; RELAY_DONE or RELAY_REFUSED). */
void web_init(net_t *net, cfg_t *cfg, const mqtt_t *mq, const poll_t *pl, const ha_t *ha, const relay_t *relay,
              const inputs_t *inputs, void (*changed)(void), int (*relay_switch)(bool on));
void web_data(uint16_t rport, const uint8_t *d, size_t n, uint32_t now_ms);
void web_closed(uint16_t rport);
void web_poll(uint32_t now_ms);

#endif
