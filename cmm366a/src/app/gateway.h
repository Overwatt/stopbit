/* gateway.h — Modbus TCP clients from net, through Stopbit's modbus (one request on the line at
 * a time), to the controller's line (RS485 or RS232) and back. A client may write only if its address is in the write list; an
 * empty list lets nobody write. Its own requests are poll's two reads, passed in by main through
 * gateway_local (tests/host.sh checks nothing else calls it or modbus_local). */
#ifndef GATEWAY_H
#define GATEWAY_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "modbus.h"
#include "net.h"

void gateway_init(net_t *net, const cfg_t *cfg);           /* also opens the controller's line */
/* A client's bytes. A new client with all MB_CLIENTS slots taken takes the slot of one that has
 * sent nothing for GATEWAY_IDLE_MS and has no request queued or on the line (one from its own
 * address first, then the one quiet longest), whose connection is closed; with no such slot it
 * is closed itself. The WiFi module doesn't always report a client's close, so a slot can stay
 * taken by a client that has gone. */
#define GATEWAY_IDLE_MS 10000u
void gateway_data(uint16_t rport, uint32_t ip, const uint8_t *d, size_t n, uint32_t now_ms);
/* New clients turned away (no slot could be taken), slots taken from quiet clients, and clients
 * closed for silence (gateway_poll). */
void gateway_counts(uint32_t *turned_away, uint32_t *replaced, uint32_t *idle_closed);
void gateway_closed(uint16_t rport);
/* The line's bytes in, modbus_poll; then a client that has sent nothing for GATEWAY_TIMEOUT_MS
 * and has no request queued or on the line is closed and its slot freed. */
#define GATEWAY_TIMEOUT_MS 300000u
void gateway_poll(uint32_t now_ms);
/* The write list or the line settings changed: re-decide may_write per client, and re-open the
 * line if its port, speed or format changed. */
void gateway_settings(const cfg_t *cfg);
void gateway_stats(mb_stats_t *s, uint8_t *clients);
/* Client i (0 .. MB_CLIENTS-1): false if the slot is free. */
bool gateway_client(int i, uint32_t *ip, bool *may_write);
bool gateway_alarm(void);                                  /* the last 3 requests timed out */
#define GATEWAY_QUIET_MS 300000u   /* no reply and no timeout this long: the link isn't known */
/* The controller link as the gateway's traffic shows it (any client's requests, and poll's):
 * known while the controller has replied or the alarm is on, and a reply or a timeout came in
 * the last GATEWAY_QUIET_MS (nobody asking for that long: not known); online while known and
 * the alarm is off. */
void gateway_link(uint32_t now_ms, bool *known, bool *online);
/* A request of the CMM's own (poll's reads): queued behind the clients' with the line timeout;
 * false if the queue is full or unit isn't 1-247. Its reply (status 0, the PDU) or failure
 * (status -1) goes to the handler with tag, from inside gateway_poll. */
bool gateway_local(uint8_t unit, const uint8_t *pdu, uint16_t len, uint32_t tag);
void gateway_local_handler(void (*fn)(uint32_t tag, int status, const uint8_t *pdu, size_t n));

#endif
