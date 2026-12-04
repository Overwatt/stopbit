/* mqtt.h — the MQTT 3.1.1 session over one TCP connection: connect with a login and a last will
 * (`offline`, retained), announce `online`, subscribe to Home Assistant's status topic (and to
 * each command topic that is set), publish at QoS 0, ping every 30 s, reconnect with backoff,
 * and say `offline` and DISCONNECT before leaving. Incoming PUBLISH is read only on the
 * subscribed topics: Home Assistant's `online`, and each command (its payload and RETAIN flag,
 * kept per topic for main to judge); nothing else that arrives is acted on. Pure C: the
 * connection goes through mqtt_io_t, time comes in as now. */
#ifndef MQTT_H
#define MQTT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mqtt_pkt.h"

#define MQTT_TX_MAX          3200     /* one message being sent (the state JSON is 3010 at most) */
#define MQTT_TOPIC_MAX       128
#define MQTT_ID_MAX          24
#define MQTT_CMD_MAX         8        /* the longest command payload kept; longer ones are read past */
#define MQTT_CMDS            2        /* command topics: 0 the relay's, 1 the USB power's (main's) */
#define MQTT_KEEPALIVE_S     60
#define MQTT_PING_MS         30000    /* a PINGREQ this often (ruling 1) */
#define MQTT_ANSWER_MS       30000    /* ... and its PINGRESP within this */
#define MQTT_CONNACK_MS      10000
#define MQTT_OPEN_MS         75000    /* a backstop: net gives up sooner (20 s for CIPSTART's answer + 45 s open timeout + the AUTOCONN before it) */
#define MQTT_REOPEN_MS       2000     /* after our own close: its CLOSED comes up to 1 s after CIPSTOP's OK (NOTES) */
#define MQTT_BYE_MS          5000     /* the goodbye's bytes this long to leave */
#define MQTT_BACKOFF_MS      5000     /* after a failure, doubling ... */
#define MQTT_BACKOFF_MAX_MS  300000   /* ... up to this */
#define MQTT_LOGIN_WAIT_MS   300000   /* after "login refused" */

enum { MQTT_OFF, MQTT_WAIT, MQTT_OPENING, MQTT_CONNECTING, MQTT_UP, MQTT_LEAVING };
enum { MQTT_WHY_NONE, MQTT_WHY_CONNECT, MQTT_WHY_NAME, MQTT_WHY_CLOSED, MQTT_WHY_TIMEOUT, MQTT_WHY_LOGIN,
       MQTT_WHY_REFUSED, MQTT_WHY_PROTOCOL };

typedef struct {
    bool   (*open)(void *ctx, const char *host, uint16_t port);   /* false: not now, try later */
    size_t (*send)(void *ctx, const uint8_t *d, size_t n);        /* bytes taken, maybe fewer than n */
    void   (*close)(void *ctx);                                    /* no event follows a close */
    void   *ctx;
} mqtt_io_t;

typedef struct {
    int      state, why;               /* why: the last failure (shown while waiting) */
    uint8_t  connack;                  /* the last CONNACK's return code */
    uint32_t connects, published, skipped;
    uint32_t retry_ms;                 /* WAIT: until the next try */
} mqtt_status_t;

typedef struct {
    mqtt_io_t io;
    char     host[65], user[65], pass[65];
    uint16_t port;
    char     id[MQTT_ID_MAX], will[MQTT_TOPIC_MAX], sub[MQTT_TOPIC_MAX];
    char     cmd[MQTT_CMDS][MQTT_TOPIC_MAX];   /* the command topics, "" for none */
    int      state, why, fail_why;
    uint8_t  connack;
    bool     link;                     /* net is up */
    uint32_t now, t_state, t_retry, t_ping, backoff_ms;
    bool     ping_out;                 /* a PINGREQ awaits its PINGRESP */
    bool     ev_connected, ev_ha_online, ev_cmd[MQTT_CMDS];
    bool     cmd_retained[MQTT_CMDS];      /* each topic's last command: RETAIN set (a stored message) */
    uint8_t  cmd_n[MQTT_CMDS], cmd_buf[MQTT_CMDS][MQTT_CMD_MAX];   /* ... and its payload */
    uint32_t connects, published;
    mqtt_rx_t rx;
    uint8_t  tx[MQTT_TX_MAX];          /* bytes not yet taken by io.send: tx[tx_off..tx_n) */
    size_t   tx_off, tx_n;
} mqtt_t;

void mqtt_init(mqtt_t *m, const mqtt_io_t *io);
/* The settings: host "" turns MQTT off. id is the client id; will is the status topic (the
 * last will and `online`); sub is Home Assistant's status topic; cmd the MQTT_CMDS command
 * topics, each "" for none. Unchanged settings: nothing happens. Changed while connected:
 * `offline` and DISCONNECT, then a fresh connect. */
void mqtt_configure(mqtt_t *m, const char *host, uint16_t port, const char *user, const char *pass,
                    const char *id, const char *will, const char *sub, const char *const cmd[MQTT_CMDS],
                    uint32_t now);
/* Call every pass. link: net is up (a change ends any wait). */
void mqtt_poll(mqtt_t *m, uint32_t now, bool link);
/* From the connection: it opened; bytes arrived; it failed or the broker closed it. */
void mqtt_opened(mqtt_t *m, uint32_t now);
void mqtt_rx(mqtt_t *m, const uint8_t *d, size_t n, uint32_t now);
void mqtt_closed(mqtt_t *m, int why, uint32_t now);

/* Publishing, one message at a time: ready when connected and the last one has gone to io.
 * begin gives where the payload goes (and how much fits); end sends it. */
bool     mqtt_ready(const mqtt_t *m);
uint8_t *mqtt_payload_begin(mqtt_t *m, const char *topic, size_t *cap);
bool     mqtt_payload_end(mqtt_t *m, const char *topic, size_t len, bool retain);
bool     mqtt_publish(mqtt_t *m, const char *topic, const void *payload, size_t len, bool retain);
/* Each true once: a connect was accepted; Home Assistant said `online`. */
bool     mqtt_take_connected(mqtt_t *m);
bool     mqtt_take_ha_online(mqtt_t *m);
/* True once per command that arrived on command topic i: its payload (at most MQTT_CMD_MAX
 * bytes, *n of them) and whether it came with RETAIN set (a stored message, sent because we
 * subscribed). A newer command on the same topic replaces one not yet taken; the other
 * topic's is kept. */
bool     mqtt_take_command(mqtt_t *m, int i, uint8_t out[MQTT_CMD_MAX], size_t *n, bool *retained);

void        mqtt_status(const mqtt_t *m, uint32_t now, mqtt_status_t *s);
const char *mqtt_state_text(int state);   /* "off", "waiting to retry", "connecting", ... */
const char *mqtt_why_text(int why);       /* "", "could not connect", "name not found", ... */

#endif
