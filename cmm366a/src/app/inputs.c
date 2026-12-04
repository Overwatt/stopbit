/* inputs.c — see inputs.h. Pure C; tests/test_inputs.c. */
#include "inputs.h"

void inputs_use(inputs_t *s, int i, uint8_t use)
{
    if (i < 0 || i >= INPUTS) return;
    s->in[i].use = use <= INPUT_OPEN ? use : INPUT_OFF;
}

void inputs_sample(inputs_t *s, const bool closed[INPUTS], uint32_t now)
{
    for (int i = 0; i < INPUTS; i++) {
        input_t *in = &s->in[i];
        if (!s->started) { in->closed = in->raw = closed[i]; in->since = now; continue; }
        if (closed[i] != in->raw) { in->raw = closed[i]; in->since = now; }   /* an edge: wait */
        else if (in->raw != in->closed && now - in->since >= INPUT_DEBOUNCE_MS) in->closed = in->raw;
    }
    s->started = true;
}

bool inputs_active(const inputs_t *s, int i)
{
    if (i < 0 || i >= INPUTS) return false;
    const input_t *in = &s->in[i];
    return in->use == INPUT_CLOSED ? in->closed : in->use == INPUT_OPEN ? !in->closed : false;
}

const char *inputs_use_text(uint8_t use)
{
    return use == INPUT_CLOSED ? "closed" : use == INPUT_OPEN ? "open" : "off";
}
