/* onoff.h — the rule for a switch command from MQTT, shared by the relay and the USB port's
 * power: exactly "ON" or "OFF", and never a retained one (a stored message, sent because we
 * subscribed, would switch something after every reconnect). Pure C; tests/test_onoff.c. */
#ifndef ONOFF_H
#define ONOFF_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* True, with *on set, for exactly "ON" or "OFF" (the n bytes at p) without RETAIN; false for
 * anything else, *on unchanged. p may be NULL when n is 0. */
bool onoff_parse(const uint8_t *p, size_t n, bool retained, bool *on);

#endif
