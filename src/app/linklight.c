#include "linklight.h"

bool linklight_step(linklight_t *s, uint32_t now, bool link, uint32_t frames)
{
    if (!link) {                              /* dark; what passes meanwhile is not shown later */
        s->flicker = false;
        s->frames = frames;
        return false;
    }
    if (s->flicker && now - s->started >= LINKLIGHT_FLICKER_MS) s->flicker = false;
    if (frames != s->frames) {
        s->frames = frames;
        if (!s->flicker && (!s->seen || now - s->started >= LINKLIGHT_PERIOD_MS)) {
            s->flicker = true;
            s->seen = true;
            s->started = now;
        }
    }
    return !s->flicker;
}
