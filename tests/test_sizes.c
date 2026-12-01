/* Settings JSON (GET /api/config) and settings lines (the export) with every text at its
 * longest and every port in use: they must fit the buffers the gateway gives them.
 *   cc [-DBOARD_N580] -Isrc/app tests/test_sizes.c src/app/cfg.c src/app/acl.c */
#include "cfg.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#ifndef RESP_MAX
#define RESP_MAX 5632           /* src/http/http.c */
#endif
#ifndef EXPORT_MAX
#define EXPORT_MAX 3456         /* src/app/api.c: static char text[] */
#endif
/* http.c: the settings JSON goes through js[RESP_MAX - 256]; the N580 keeps 512 spare. */
#define JSON_MAX (RESP_MAX - 256)
#define JSON_SPARE (PORTS == 8 ? 512 : 0)
/* api.c writes before the lines, into the same text[]: "# Settings of <name 31> (<host 15>), firmware <23>, <20>\n"
 * and the 70-byte second line: at most 120 + 70. */
#define HEADER_MAX 190

static void fill(char *s, size_t n, char ch) { memset(s, ch, n - 1); s[n - 1] = 0; }

int main(void)
{
    static cfg_t c;
    static char out[65536];
    cfg_defaults(&c);
    fill(c.device_name, sizeof c.device_name, 'n');
    fill(c.mqtt.host, sizeof c.mqtt.host, 'h');
    fill(c.mqtt.user, sizeof c.mqtt.user, 'u');
    fill(c.more.ntp, sizeof c.more.ntp, 't');
    fill(c.more.topic, sizeof c.more.topic, 'p');
    for (int i = 0; i < PORTS; i++) {
        port_cfg_t *p = &c.port[i];
        fill(p->name, sizeof p->name, 'a');
        fill(p->remote_host, sizeof p->remote_host, 'r');
        p->baud = 1000000; p->local_port = p->remote_port = 65535; p->gap_ms = p->packet_len = 65535;
        c.more.modbus_timeout[i] = 65535;
        c.more.ip[i][0] = 255; c.more.ip[i][1] = 255; c.more.ip[i][2] = 255; c.more.ip[i][3] = 255;
        c.access[i].n = ACL_MAX;
        for (int k = 0; k < ACL_MAX; k++)            /* 255.255.255.254/31 read: the longest text */
            c.access[i].e[k] = (acl_ent_t){ .ip = 0xFEFFFFFFu, .bits = 31, .write = 0 };
    }
    size_t j = cfg_json(&c, out, sizeof out), l = cfg_lines(&c, out, sizeof out);
    printf("ports %d: json %zu of %d (reply limit %d), lines %zu of %d (header %d)\n", PORTS, j, RESP_MAX, JSON_MAX, l, EXPORT_MAX, HEADER_MAX);
    assert(j && j + JSON_SPARE < JSON_MAX);
    assert(l && l + HEADER_MAX < EXPORT_MAX);   /* the export's header comes first */
    puts("ok");
    return 0;
}
