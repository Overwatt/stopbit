/* proto.c — see proto.h. */
#include "proto.h"
#include <stdio.h>
#include <string.h>
#include "ip4.h"
#include "sha256.h"
#include "signreq.h"
#include "wipe.h"

void proto_host(const uint8_t uid[12], char out[PROTO_HOST_MAX])
{
    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < 12; i++) { h ^= uid[i]; h *= 0x01000193u; }
    snprintf(out, PROTO_HOST_MAX, "cmm366a-%06lx", (unsigned long)(h & 0xFFFFFFu));
}

void proto_mac(const uint8_t uid[12], char out[18])
{
    sha256_t s;
    uint8_t d[32];
    sha256_init(&s);
    sha256_update(&s, uid, 12);
    sha256_final(&s, d);
    snprintf(out, 18, "02:%02x:%02x:%02x:%02x:%02x", d[0], d[1], d[2], d[3], d[4]);
}

uint32_t proto_boots(uint32_t a, uint32_t b, bool *lost, uint32_t *a_out, uint32_t *b_out)
{
    uint32_t n;
    *lost = b != ~a;
    n = *lost ? 1 : a + 1;
    if (n == 0) n = 1;
    *a_out = n;
    *b_out = ~n;
    return n;
}

static size_t fit(int n, size_t cap) { return n > 0 && (size_t)n < cap ? (size_t)n : 0; }

size_t proto_status_json(const proto_status_t *s, char *out, size_t cap)
{
    char ip[24] = "null";
    if (s->ip) {
        char a[16];
        ip4_fmt(s->ip, a);
        snprintf(ip, sizeof ip, "\"%s\"", a);
    }
    return fit(snprintf(out, cap, "{\"mode\":\"app\",\"board\":\"cmm366a\",\"version\":\"%s\",\"host\":\"%s\","
                        "\"mac\":\"%s\",\"ip\":%s,\"uptime_ms\":%lu,\"boots\":%lu,\"running_slot\":%d,"
                        "\"slots\":%s,\"crashes\":%lu,\"start\":\"%s\",\"loader\":\"%s\"}",
                        s->version, s->host, s->mac, ip, (unsigned long)s->uptime_ms, (unsigned long)s->boots,
                        s->running_slot, s->slots, (unsigned long)s->crashes, s->start, s->loader), cap);
}

size_t proto_login_json(bool set, const uint8_t salt[16], char *out, size_t cap)
{
    char h[33] = "";
    if (set) for (int i = 0; i < 16; i++) snprintf(h + 2 * i, 3, "%02x", salt[i]);
    return fit(snprintf(out, cap, "{\"password_set\":%s,\"salt\":\"%s\",\"update_key\":false}",
                        set ? "true" : "false", h), cap);
}

size_t proto_hardware_json(char *out, size_t cap)
{
    return fit(snprintf(out, cap, "{\"board\":\"cmm366a\",\"mcu\":\"STM32F205RE\",\"wifi\":\"EMC3290\"}"), cap);
}

size_t proto_settings_json(const cfg_t *c, char *out, size_t cap)
{
    static char text[1024];             /* the longest lines are about 700 bytes (test_proto) */
    static const char head[] = "{\"text\":\"";
    size_t tn = cfg_lines(c, text, sizeof text);
    if (!tn || cap < sizeof head + 3) return 0;
    size_t at = sizeof head - 1;
    memcpy(out, head, at);
    for (size_t i = 0; i < tn; i++) {
        char e[8];
        size_t en;
        unsigned char ch = (unsigned char)text[i];
        if (ch == '"' || ch == '\\') { e[0] = '\\'; e[1] = (char)ch; en = 2; }
        else if (ch == '\n') { e[0] = '\\'; e[1] = 'n'; en = 2; }
        else if (ch < 0x20) { snprintf(e, sizeof e, "\\u%04x", ch); en = 6; }
        else { e[0] = (char)ch; en = 1; }
        if (at + en + 3 > cap) return 0;            /* and room for "}, NUL */
        memcpy(out + at, e, en);
        at += en;
    }
    memcpy(out + at, "\"}", 3);
    return at + 2;
}

int proto_take_mqtt_pass(char *body, size_t *len, const uint8_t key[32], const char *nonce,
                         char pass[CFG_MQTT_PASS_MAX + 1])
{
    static const char K[] = "mqtt_pass_enc=";
    const size_t kl = sizeof K - 1;
    size_t n = *len, pos = 0;
    memset(pass, 0, CFG_MQTT_PASS_MAX + 1);
    while (pos < n) {
        size_t e = pos;
        while (e < n && body[e] != '\n') e++;
        size_t ll = e - pos;
        if (ll >= kl && !memcmp(body + pos, K, kl)) {
            size_t vl = ll - kl;
            if (vl && body[pos + kl + vl - 1] == '\r') vl--;
            if (vl != 128) return -1;
            char hx[129];
            uint8_t v[64], pad[64];
            memcpy(hx, body + pos + kl, 128);
            hx[128] = 0;
            bool good = signreq_unhex(hx, v, 64);
            if (good) {
                signreq_pad(key, "mqttpw0\n", nonce, pad);
                signreq_pad(key, "mqttpw1\n", nonce, pad + 32);
                for (int i = 0; i < 64; i++) v[i] ^= pad[i];
                size_t m = 0;
                while (m < 64 && v[m]) m++;
                good = m >= 1 && m <= 63;
                for (size_t i = 0; good && i < m; i++) if (v[i] < 0x20 || v[i] > 0x7e) good = false;
                for (size_t i = m; good && i < 64; i++) if (v[i]) good = false;
                if (good) memcpy(pass, v, m);
            }
            wipe(v, sizeof v); wipe(pad, sizeof pad); wipe(hx, sizeof hx);
            if (!good) return -1;
            size_t cut = e < n ? e + 1 : e;             /* the line, and its newline if any */
            memmove(body + pos, body + cut, n - cut);
            *len = n - (cut - pos);
            wipe(body + *len, cut - pos);
            return 1;
        }
        pos = e + 1;
    }
    return 0;
}

bool proto_new_key(const char *body, size_t len, const uint8_t key[32], const char *nonce,
                   uint8_t salt_out[16], uint8_t key_out[32])
{
    char s[33], k[65];
    uint8_t pad[32], acc = 0;
    if (len != 5 + 32 + 5 + 64 || memcmp(body, "salt=", 5) ||
        (body[37] != '&' && body[37] != '\n') || memcmp(body + 38, "key=", 4)) return false;
    memcpy(s, body + 5, 32); s[32] = 0;
    memcpy(k, body + 42, 64); k[64] = 0;
    bool ok = signreq_unhex(s, salt_out, 16) && signreq_unhex(k, key_out, 32);
    if (ok) {
        signreq_pad(key, "newkey\n", nonce, pad);
        for (int i = 0; i < 32; i++) { key_out[i] ^= pad[i]; acc |= key_out[i]; }
        ok = acc != 0;
    }
    wipe(pad, sizeof pad); wipe(k, sizeof k);
    return ok;
}
