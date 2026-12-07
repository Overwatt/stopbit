/* proto.h — the parts of Stopbit's protocol (tools/stopbitlib.py) that need no hardware: the
 * identity (host, mac), the boot count's check, the bodies of /status, /api/login,
 * /api/hardware and /api/settings, and the secrets that arrive under a pad. Pure C. */
#ifndef PROTO_H
#define PROTO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"

#define PROTO_HOST_MAX 16       /* "cmm366a-" + 6 hex + NUL */

/* "cmm366a-" and the low 24 bits of FNV-1a over the chip's 96-bit ID: the same hash as
 * ha_node_id (ha.c), so the host and the Home Assistant node share their digits. */
void proto_host(const uint8_t uid[12], char out[PROTO_HOST_MAX]);
/* A locally administered unicast MAC, "02:" and the first 5 bytes of SHA-256(uid): an identity
 * for the Manager, stable across reflashes and module swaps (the module's own MAC is unknown). */
void proto_mac(const uint8_t uid[12], char out[18]);
/* The boot count from two backup registers. A pair that checks out (b == ~a) counts on from a;
 * anything else starts at 1 with *lost set. Returns the count; *a_out, *b_out are to be
 * written back. */
uint32_t proto_boots(uint32_t a, uint32_t b, bool *lost, uint32_t *a_out, uint32_t *b_out);

typedef struct {
    const char *version, *host, *mac;
    uint32_t ip;                /* network byte order; 0: not known */
    uint32_t uptime_ms, boots;
    int running_slot;           /* 0 (A) or 1 (B) */
    const char *slots;          /* fwup_slots_json's array */
    uint32_t crashes;           /* the loader's crash count */
    const char *start, *loader; /* how the loader chose the slot; its version, or "none" */
} proto_status_t;
/* Each returns the length written (with a NUL after it), or 0 if out (cap) is too small. */
size_t proto_status_json(const proto_status_t *s, char *out, size_t cap);
size_t proto_login_json(bool set, const uint8_t salt[16], char *out, size_t cap);
size_t proto_hardware_json(char *out, size_t cap);
size_t proto_settings_json(const cfg_t *c, char *out, size_t cap);   /* {"text":"name=value\n..."} */

/* Takes a "mqtt_pass_enc=<128 hex>" line out of body (in place; *len shrinks; the freed tail is
 * wiped), decrypting it with HMAC(key, "mqttpw0\n" nonce) || HMAC(key, "mqttpw1\n" nonce) into
 * pass (zero-filled, NUL-terminated). 0: no such line (body unchanged, pass ""); 1: taken; -1:
 * malformed, or not 1 to 63 printable characters followed by zeros. */
int proto_take_mqtt_pass(char *body, size_t *len, const uint8_t key[32], const char *nonce,
                         char pass[CFG_MQTT_PASS_MAX + 1]);
/* POST /api/password's body, exactly "salt=<32 hex>\nkey=<64 hex>" (Stopbit's form; '&' is
 * taken too), the key XORed with
 * HMAC(key, "newkey\n" nonce). False if malformed, or if the new key would be all zero. */
bool proto_new_key(const char *body, size_t len, const uint8_t key[32], const char *nonce,
                   uint8_t salt_out[16], uint8_t key_out[32]);
#endif
