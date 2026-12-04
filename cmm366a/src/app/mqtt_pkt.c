/* mqtt_pkt.c — see mqtt_pkt.h. Pure C; tests/test_mqtt_pkt.c. */
#include "mqtt_pkt.h"
#include <string.h>

enum { RX_FIRST, RX_LEN, RX_BODY };

size_t mqtt_len_encode(uint32_t v, uint8_t out[4])
{
    if (v > MQTT_LEN_MAX) return 0;
    size_t k = 0;
    do {
        uint8_t b = (uint8_t)(v % 128);
        v /= 128;
        out[k++] = (uint8_t)(v ? b | 0x80 : b);
    } while (v);
    return k;
}

/* A length-prefixed string. */
static uint8_t *put_s(uint8_t *p, const char *s)
{
    size_t k = strlen(s);
    *p++ = (uint8_t)(k >> 8);
    *p++ = (uint8_t)k;
    memcpy(p, s, k);
    return p + k;
}

/* The fixed header: type byte and remaining length. 0 if the whole packet won't fit. */
static size_t head(uint8_t *out, size_t cap, uint8_t first, size_t rem)
{
    uint8_t lb[4];
    size_t ln = mqtt_len_encode(rem > MQTT_LEN_MAX ? MQTT_LEN_MAX + 1u : (uint32_t)rem, lb);
    if (!ln || 1 + ln + rem > cap) return 0;
    out[0] = first;
    memcpy(out + 1, lb, ln);
    return 1 + ln;
}

size_t mqtt_connect(uint8_t *out, size_t cap, const char *id, uint16_t keepalive_s, const char *will_topic,
                    const char *will_msg, const char *user, const char *pass)
{
    bool will = will_topic != NULL, u = user && user[0], pw = u && pass && pass[0];
    size_t rem = 10 + 2 + strlen(id);
    if (will) rem += 4 + strlen(will_topic) + strlen(will_msg);
    if (u) rem += 2 + strlen(user);
    if (pw) rem += 2 + strlen(pass);
    size_t h = head(out, cap, MQTT_CONNECT << 4, rem);
    if (!h) return 0;
    uint8_t *p = out + h;
    static const uint8_t proto[7] = { 0, 4, 'M', 'Q', 'T', 'T', 4 };   /* "MQTT", level 4 (3.1.1) */
    memcpy(p, proto, 7); p += 7;
    *p++ = (uint8_t)((u ? 0x80 : 0) | (pw ? 0x40 : 0) | (will ? 0x24 : 0) | 0x02);   /* will: retain + flag */
    *p++ = (uint8_t)(keepalive_s >> 8);
    *p++ = (uint8_t)keepalive_s;
    p = put_s(p, id);
    if (will) { p = put_s(p, will_topic); p = put_s(p, will_msg); }
    if (u) p = put_s(p, user);
    if (pw) p = put_s(p, pass);
    return (size_t)(p - out);
}

size_t mqtt_publish_header(uint8_t *out, size_t cap, const char *topic, size_t payload_len, bool retain)
{
    size_t tl = strlen(topic);
    uint8_t lb[4];
    size_t ln = mqtt_len_encode(2 + tl + payload_len > MQTT_LEN_MAX ? MQTT_LEN_MAX + 1u : (uint32_t)(2 + tl + payload_len), lb);
    if (!ln || 1 + ln + 2 + tl > cap) return 0;
    out[0] = (uint8_t)(MQTT_PUBLISH << 4 | (retain ? 1 : 0));
    memcpy(out + 1, lb, ln);
    return (size_t)(put_s(out + 1 + ln, topic) - out);
}

size_t mqtt_subscribe(uint8_t *out, size_t cap, uint16_t packet_id, const char *topic)
{
    size_t h = head(out, cap, MQTT_SUBSCRIBE << 4 | 0x02, 2 + 2 + strlen(topic) + 1);
    if (!h) return 0;
    uint8_t *p = out + h;
    *p++ = (uint8_t)(packet_id >> 8);
    *p++ = (uint8_t)packet_id;
    p = put_s(p, topic);
    *p++ = 0;                                  /* QoS 0 */
    return (size_t)(p - out);
}

static size_t two(uint8_t *out, size_t cap, uint8_t first)
{
    if (cap < 2) return 0;
    out[0] = first;
    out[1] = 0;
    return 2;
}
size_t mqtt_pingreq(uint8_t *out, size_t cap) { return two(out, cap, MQTT_PINGREQ << 4); }
size_t mqtt_disconnect(uint8_t *out, size_t cap) { return two(out, cap, MQTT_DISCONNECT << 4); }

void mqtt_rx_init(mqtt_rx_t *r) { memset(r, 0, sizeof *r); }

bool mqtt_rx_feed(mqtt_rx_t *r, const uint8_t *d, size_t n, mqtt_packet_cb cb, void *ctx)
{
    while (n--) {
        uint8_t c = *d++;
        switch (r->stage) {
        case RX_FIRST:
            r->first = c; r->len = 0; r->mult = 1; r->nlen = 0;
            r->stage = RX_LEN;
            break;
        case RX_LEN:
            r->len += (uint32_t)(c & 0x7F) * r->mult;
            r->nlen++;
            if (c & 0x80) {
                if (r->nlen == 4) { uint32_t s = r->skipped; mqtt_rx_init(r); r->skipped = s; return false; }
                r->mult *= 128;
                break;
            }
            r->got = 0;
            if (r->len) { r->stage = RX_BODY; break; }
            r->stage = RX_FIRST;
            cb(ctx, r->first, r->buf, 0);
            break;
        default:                               /* RX_BODY */
            if (r->got < MQTT_RX_MAX) r->buf[r->got] = c;
            if (++r->got < r->len) break;
            r->stage = RX_FIRST;
            if (r->len <= MQTT_RX_MAX) cb(ctx, r->first, r->buf, r->len);
            else r->skipped++;
            break;
        }
    }
    return true;
}
