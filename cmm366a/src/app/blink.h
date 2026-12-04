/* blink.h — an LED that flashes once per event. The caller passes a running count of events (the
 * gateway's replies from the controller) and the time; blink_update says whether the LED is lit.
 * Each flash is BLINK_ON_MS lit, then at least BLINK_GAP_MS dark, so flashes stay visible however
 * fast the events come; events during a flash or its gap are merged into one more flash.
 * Pure C; times in ms, safe across the counter's wrap. */
#ifndef BLINK_H
#define BLINK_H
#include <stdbool.h>
#include <stdint.h>

#define BLINK_ON_MS  50
#define BLINK_GAP_MS 50

typedef struct {
    uint32_t seen;      /* the count at the last update */
    uint32_t end;       /* when the current phase ends */
    uint8_t  phase;     /* dark, lit, or the gap after a flash */
    bool     pending;   /* an event is waiting for its flash */
} blink_t;

void blink_init(blink_t *b, uint32_t count);    /* count: where the events start (not an event) */
bool blink_update(blink_t *b, uint32_t count, uint32_t now_ms);

#endif
