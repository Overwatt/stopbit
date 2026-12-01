/*
 * linklight.h — The LINK light: on while the network has a link, with a short off-flicker
 * when frames pass, at most a few times a second. Pure, so the host tests it.
 */
#ifndef LINKLIGHT_H
#define LINKLIGHT_H
#include <stdbool.h>
#include <stdint.h>

#define LINKLIGHT_FLICKER_MS 30u     /* how long it goes dark for a frame */
#define LINKLIGHT_PERIOD_MS  250u    /* at the earliest between two flickers' starts */

typedef struct { uint32_t frames, started; bool flicker, seen; } linklight_t;

/* Whether the light should be lit now. `frames` is a count of frames received and sent. */
bool linklight_step(linklight_t *s, uint32_t now_ms, bool link, uint32_t frames);
#endif
