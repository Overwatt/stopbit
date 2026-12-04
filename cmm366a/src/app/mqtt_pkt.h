/* mqtt_pkt.h — MQTT 3.1.1 packets: encoders for what the firmware sends (CONNECT, PUBLISH at
 * QoS 0, SUBSCRIBE, PINGREQ, DISCONNECT) and a parser for incoming bytes in any pieces. Pure C;
 * byte layouts per the OASIS MQTT 3.1.1 standard. */
#ifndef MQTT_PKT_H
#define MQTT_PKT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MQTT_RX_MAX   256             /* the largest incoming packet body kept; larger ones are skipped */
#define MQTT_LEN_MAX  268435455u      /* the remaining length's largest value (4 bytes) */

enum { MQTT_CONNECT = 1, MQTT_CONNACK = 2, MQTT_PUBLISH = 3, MQTT_PUBACK = 4, MQTT_SUBSCRIBE = 8,
       MQTT_SUBACK = 9, MQTT_PINGREQ = 12, MQTT_PINGRESP = 13, MQTT_DISCONNECT = 14 };

/* The remaining-length field: 1 to 4 bytes; 0 if v is over MQTT_LEN_MAX. */
size_t mqtt_len_encode(uint32_t v, uint8_t out[4]);
/* Each returns the packet's length, or 0 if it doesn't fit in cap.
 * CONNECT: clean session; will_topic NULL for no will (else will_msg, QoS 0, retained); user
 * "" for no username; the password goes only with a username. */
size_t mqtt_connect(uint8_t *out, size_t cap, const char *id, uint16_t keepalive_s, const char *will_topic,
                    const char *will_msg, const char *user, const char *pass);
/* PUBLISH at QoS 0: the fixed header, the topic, nothing else; the payload_len bytes follow. */
size_t mqtt_publish_header(uint8_t *out, size_t cap, const char *topic, size_t payload_len, bool retain);
size_t mqtt_subscribe(uint8_t *out, size_t cap, uint16_t packet_id, const char *topic);   /* one topic, QoS 0 */
size_t mqtt_pingreq(uint8_t *out, size_t cap);
size_t mqtt_disconnect(uint8_t *out, size_t cap);

/* A whole packet: its first byte (type << 4 | flags) and body (everything after the length). */
typedef void (*mqtt_packet_cb)(void *ctx, uint8_t first, const uint8_t *body, size_t n);
typedef struct {
    uint8_t  stage;                   /* mqtt_pkt.c's: first byte, length, body */
    uint8_t  first;
    uint8_t  nlen;                    /* length bytes so far */
    uint32_t len, got, mult;
    uint8_t  buf[MQTT_RX_MAX];
    uint32_t skipped;                 /* packets too large for buf, read past */
} mqtt_rx_t;
void mqtt_rx_init(mqtt_rx_t *r);
/* Bytes from the broker, any pieces. cb gets each whole packet. False: a remaining length
 * longer than 4 bytes (the stream is broken: close the connection). */
bool mqtt_rx_feed(mqtt_rx_t *r, const uint8_t *d, size_t n, mqtt_packet_cb cb, void *ctx);

#endif
