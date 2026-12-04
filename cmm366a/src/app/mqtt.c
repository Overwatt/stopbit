/* mqtt.c — see mqtt.h. Pure C; tests/test_mqtt.c. */
#include "mqtt.h"
#include <stdio.h>
#include <string.h>
#include "wipe.h"

void mqtt_init(mqtt_t *m, const mqtt_io_t *io)
{
    memset(m, 0, sizeof *m);
    m->io = *io;
    m->state = MQTT_OFF;
    m->backoff_ms = MQTT_BACKOFF_MS;
}

static bool append(mqtt_t *m, const uint8_t *d, size_t n)
{
    if (m->tx_n + n > MQTT_TX_MAX) return false;
    memcpy(m->tx + m->tx_n, d, n);
    m->tx_n += n;
    return true;
}

static void append_publish(mqtt_t *m, const char *topic, const char *payload, bool retain)
{
    uint8_t h[5 + 2 + MQTT_TOPIC_MAX];
    size_t pl = strlen(payload), hl = mqtt_publish_header(h, sizeof h, topic, pl, retain);
    if (hl && m->tx_n + hl + pl <= MQTT_TX_MAX) { append(m, h, hl); append(m, (const uint8_t *)payload, pl); }
}

/* Hand what io takes to it; once all has gone, wipe the buffer (CONNECT held the password). */
static void drain(mqtt_t *m)
{
    if (m->tx_off < m->tx_n) m->tx_off += m->io.send(m->io.ctx, m->tx + m->tx_off, m->tx_n - m->tx_off);
    if (m->tx_n && m->tx_off >= m->tx_n) {
        wipe(m->tx, m->tx_n);
        m->tx_off = m->tx_n = 0;
    }
}

static void forget(mqtt_t *m)
{
    wipe(m->tx, m->tx_n);
    m->tx_off = m->tx_n = 0;
    mqtt_rx_init(&m->rx);
    m->ping_out = false;
}

/* After leaving or a failure: wait (or stop, with no host). */
static void wait_for(mqtt_t *m, uint32_t ms)
{
    m->state = m->host[0] ? MQTT_WAIT : MQTT_OFF;
    m->t_retry = m->now + ms;
}

static void fail(mqtt_t *m, int why)
{
    m->io.close(m->io.ctx);
    forget(m);
    m->why = why;
    if (why == MQTT_WHY_LOGIN) { wait_for(m, MQTT_LOGIN_WAIT_MS); return; }
    wait_for(m, m->backoff_ms);
    m->backoff_ms = m->backoff_ms * 2 < MQTT_BACKOFF_MAX_MS ? m->backoff_ms * 2 : MQTT_BACKOFF_MAX_MS;
}

/* Connected: `online` (retained) on our status topic, and the subscriptions: Home
 * Assistant's status (packet id 1), then each command topic that is set (packet id 2 + its
 * index). */
static void up(mqtt_t *m)
{
    m->state = MQTT_UP;
    m->why = MQTT_WHY_NONE;
    m->backoff_ms = MQTT_BACKOFF_MS;
    m->connects++;
    m->ev_connected = true;
    m->t_ping = m->now;
    m->ping_out = false;
    append_publish(m, m->will, "online", true);
    uint8_t b[4 + 2 + MQTT_TOPIC_MAX + 1];
    size_t n = mqtt_subscribe(b, sizeof b, 1, m->sub);
    if (n) append(m, b, n);
    for (int i = 0; i < MQTT_CMDS; i++)
        if (m->cmd[i][0] && (n = mqtt_subscribe(b, sizeof b, (uint16_t)(2 + i), m->cmd[i])) != 0) append(m, b, n);
}

/* `offline` (retained) on the status topic, then DISCONNECT, after whatever is half sent. */
static void bye(mqtt_t *m)
{
    append_publish(m, m->will, "offline", true);
    uint8_t d[2];
    append(m, d, mqtt_disconnect(d, sizeof d));
    m->state = MQTT_LEAVING;
    m->t_state = m->now;
}

void mqtt_configure(mqtt_t *m, const char *host, uint16_t port, const char *user, const char *pass,
                    const char *id, const char *will, const char *sub, const char *const cmd[MQTT_CMDS],
                    uint32_t now)
{
    m->now = now;
    bool same_cmds = true;
    for (int i = 0; i < MQTT_CMDS; i++) same_cmds = same_cmds && !strcmp(cmd[i], m->cmd[i]);
    if (!strcmp(host, m->host) && port == m->port && !strcmp(user, m->user) && !strcmp(pass, m->pass) &&
        !strcmp(id, m->id) && !strcmp(will, m->will) && !strcmp(sub, m->sub) && same_cmds) return;
    bool closed_here = false;
    if (m->state == MQTT_UP) bye(m);                       /* on the old status topic */
    else if (m->state == MQTT_OPENING || m->state == MQTT_CONNECTING) {
        m->io.close(m->io.ctx);
        forget(m);
        closed_here = true;
    }
    wipe(m->pass, sizeof m->pass);
    snprintf(m->host, sizeof m->host, "%s", host);
    snprintf(m->user, sizeof m->user, "%s", user);
    snprintf(m->pass, sizeof m->pass, "%s", pass);
    snprintf(m->id, sizeof m->id, "%s", id);
    snprintf(m->will, sizeof m->will, "%s", will);
    snprintf(m->sub, sizeof m->sub, "%s", sub);
    for (int i = 0; i < MQTT_CMDS; i++) snprintf(m->cmd[i], sizeof m->cmd[i], "%s", cmd[i]);
    m->port = port;
    m->why = MQTT_WHY_NONE;
    m->backoff_ms = MQTT_BACKOFF_MS;
    if (m->state != MQTT_LEAVING) wait_for(m, closed_here ? MQTT_REOPEN_MS : 0);   /* our own close: let its CLOSED pass */
}

void mqtt_poll(mqtt_t *m, uint32_t now, bool link)
{
    m->now = now;
    if (link != m->link) {
        m->link = link;
        if (link && m->state == MQTT_WAIT) { m->backoff_ms = MQTT_BACKOFF_MS; m->t_retry = now; }
    }
    switch (m->state) {
    case MQTT_WAIT:
        if (!link || (int32_t)(now - m->t_retry) < 0) return;
        if (m->io.open(m->io.ctx, m->host, m->port)) { m->state = MQTT_OPENING; m->t_state = now; }
        return;
    case MQTT_OPENING:
        if (now - m->t_state >= MQTT_OPEN_MS) fail(m, MQTT_WHY_TIMEOUT);
        return;
    case MQTT_CONNECTING:
        drain(m);
        if (now - m->t_state >= MQTT_CONNACK_MS) fail(m, MQTT_WHY_TIMEOUT);
        return;
    case MQTT_UP:
        if (m->ping_out) {
            if (now - m->t_ping >= MQTT_ANSWER_MS) { fail(m, MQTT_WHY_TIMEOUT); return; }
        } else if (now - m->t_ping >= MQTT_PING_MS) {
            uint8_t p[2];
            if (append(m, p, mqtt_pingreq(p, sizeof p))) { m->ping_out = true; m->t_ping = now; }
        }
        drain(m);
        return;
    case MQTT_LEAVING:
        drain(m);
        if (m->tx_n == 0 || now - m->t_state >= MQTT_BYE_MS) {
            m->io.close(m->io.ctx);
            forget(m);
            wait_for(m, MQTT_REOPEN_MS);                 /* the new settings, once the CLOSED has passed */
        }
        return;
    default:                                             /* OFF */
        return;
    }
}

void mqtt_opened(mqtt_t *m, uint32_t now)
{
    m->now = now;
    if (m->state != MQTT_OPENING) return;
    forget(m);
    m->tx_n = mqtt_connect(m->tx, MQTT_TX_MAX, m->id, MQTT_KEEPALIVE_S, m->will, "offline", m->user, m->pass);
    m->state = MQTT_CONNECTING;
    m->t_state = now;
    m->fail_why = MQTT_WHY_NONE;
}

static void on_packet(void *ctx, uint8_t first, const uint8_t *b, size_t n)
{
    mqtt_t *m = ctx;
    if (m->fail_why) return;
    switch (first >> 4) {
    case MQTT_CONNACK:
        if (m->state != MQTT_CONNECTING || n != 2) { m->fail_why = MQTT_WHY_PROTOCOL; return; }
        m->connack = b[1];
        if (b[1] == 0) up(m);
        else m->fail_why = b[1] == 4 || b[1] == 5 ? MQTT_WHY_LOGIN : MQTT_WHY_REFUSED;
        return;
    case MQTT_PINGRESP:
        m->ping_out = false;
        return;
    case MQTT_PUBLISH: {
        if (n < 2) { m->fail_why = MQTT_WHY_PROTOCOL; return; }
        size_t tl = (size_t)b[0] << 8 | b[1], off = 2 + tl + ((first >> 1 & 3) ? 2 : 0);
        if (off > n) { m->fail_why = MQTT_WHY_PROTOCOL; return; }
        if (m->state != MQTT_UP) return;
        if (tl == strlen(m->sub) && !memcmp(b + 2, m->sub, tl) && n - off == 6 && !memcmp(b + off, "online", 6)) {
            m->ev_ha_online = true;
            return;
        }
        for (int i = 0; i < MQTT_CMDS; i++)              /* each command topic keeps its own last command */
            if (m->cmd[i][0] && tl == strlen(m->cmd[i]) && !memcmp(b + 2, m->cmd[i], tl) && n - off <= MQTT_CMD_MAX) {
                memcpy(m->cmd_buf[i], b + off, n - off);
                m->cmd_n[i] = (uint8_t)(n - off);
                m->cmd_retained[i] = first & 1;
                m->ev_cmd[i] = true;
                return;
            }
        return;                                          /* QoS 0 only (subscribed at 0): no PUBACK */
    }
    default:                                             /* SUBACK and anything else: read past */
        return;
    }
}

void mqtt_rx(mqtt_t *m, const uint8_t *d, size_t n, uint32_t now)
{
    m->now = now;
    if (m->state != MQTT_CONNECTING && m->state != MQTT_UP && m->state != MQTT_LEAVING) return;
    m->fail_why = MQTT_WHY_NONE;
    if (!mqtt_rx_feed(&m->rx, d, n, on_packet, m)) m->fail_why = MQTT_WHY_PROTOCOL;
    if (m->fail_why) fail(m, m->fail_why);
}

void mqtt_closed(mqtt_t *m, int why, uint32_t now)
{
    m->now = now;
    if (m->state == MQTT_LEAVING) { forget(m); wait_for(m, MQTT_REOPEN_MS); return; }   /* our close's CLOSED, but wait out any stray one */
    if (m->state != MQTT_OPENING && m->state != MQTT_CONNECTING && m->state != MQTT_UP) return;
    fail(m, why);
}

bool mqtt_ready(const mqtt_t *m) { return m->state == MQTT_UP && m->tx_n == 0; }

uint8_t *mqtt_payload_begin(mqtt_t *m, const char *topic, size_t *cap)
{
    size_t tl = strlen(topic);
    if (!mqtt_ready(m) || tl >= MQTT_TOPIC_MAX) return NULL;
    *cap = MQTT_TX_MAX - (5 + 2 + tl);
    return m->tx + 5 + 2 + tl;
}

bool mqtt_payload_end(mqtt_t *m, const char *topic, size_t len, bool retain)
{
    size_t tl = strlen(topic), off = 5 + 2 + tl;
    uint8_t h[5 + 2 + MQTT_TOPIC_MAX];
    if (!mqtt_ready(m) || tl >= MQTT_TOPIC_MAX || len > MQTT_TX_MAX - off) return false;
    size_t hl = mqtt_publish_header(h, sizeof h, topic, len, retain);
    if (!hl) return false;
    memcpy(m->tx + off - hl, h, hl);                     /* the header just before the payload */
    m->tx_off = off - hl;
    m->tx_n = off + len;
    m->published++;
    return true;
}

bool mqtt_publish(mqtt_t *m, const char *topic, const void *payload, size_t len, bool retain)
{
    size_t cap;
    uint8_t *p = mqtt_payload_begin(m, topic, &cap);
    if (!p || len > cap) return false;
    memcpy(p, payload, len);
    return mqtt_payload_end(m, topic, len, retain);
}

bool mqtt_take_connected(mqtt_t *m) { bool e = m->ev_connected; m->ev_connected = false; return e; }
bool mqtt_take_ha_online(mqtt_t *m) { bool e = m->ev_ha_online; m->ev_ha_online = false; return e; }

bool mqtt_take_command(mqtt_t *m, int i, uint8_t out[MQTT_CMD_MAX], size_t *n, bool *retained)
{
    if (i < 0 || i >= MQTT_CMDS || !m->ev_cmd[i]) return false;
    m->ev_cmd[i] = false;
    memcpy(out, m->cmd_buf[i], m->cmd_n[i]);
    *n = m->cmd_n[i];
    *retained = m->cmd_retained[i];
    return true;
}

void mqtt_status(const mqtt_t *m, uint32_t now, mqtt_status_t *s)
{
    memset(s, 0, sizeof *s);
    s->state = m->state;
    s->why = m->why;
    s->connack = m->connack;
    s->connects = m->connects;
    s->published = m->published;
    s->skipped = m->rx.skipped;
    if (m->state == MQTT_WAIT && (int32_t)(m->t_retry - now) > 0) s->retry_ms = m->t_retry - now;
}

const char *mqtt_state_text(int state)
{
    static const char *const T[] = { "off", "waiting to retry", "connecting", "logging in", "connected", "disconnecting" };
    return state >= 0 && state <= MQTT_LEAVING ? T[state] : "?";
}

const char *mqtt_why_text(int why)
{
    static const char *const T[] = { "", "could not connect", "name not found", "connection closed", "no answer",
                                     "login refused", "refused", "bad data from the broker" };
    return why >= 0 && why <= MQTT_WHY_PROTOCOL ? T[why] : "?";
}
