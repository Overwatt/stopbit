/* inputs.h — the CMM's two dry-contact inputs (terminals 3 INPUT1 and 4 INPUT2, active when
 * connected to B-): each one's use (the input1 and input2 settings), its debounced contact, and
 * whether it is active. main samples the pins (board_input) every pass of its loop and once at
 * start. Read only: nothing here drives anything. A zeroed inputs_t is both inputs off. Pure C;
 * tests/test_inputs.c. */
#ifndef INPUTS_H
#define INPUTS_H
#include <stdbool.h>
#include <stdint.h>

#define INPUTS            2
#define INPUT_DEBOUNCE_MS 100   /* a contact's new level counts once it has held this long */
enum { INPUT_OFF, INPUT_CLOSED, INPUT_OPEN };   /* use; the same numbers as config's CFG_INPUT_* */
typedef struct {
    uint8_t  use;               /* INPUT_OFF (not used), INPUT_CLOSED or INPUT_OPEN */
    bool     closed;            /* the debounced contact */
    bool     raw;               /* the last sample */
    uint32_t since;             /* when raw last changed */
} input_t;
typedef struct { input_t in[INPUTS]; bool started; } inputs_t;

/* i 0 (input 1) or 1 (input 2); another i changes nothing. A use above INPUT_OPEN is off. */
void inputs_use(inputs_t *s, int i, uint8_t use);
/* The pins now: closed[i] true while input i's contact is closed. The first call takes them as
 * they are; after that, a level counts once the samples have shown it for INPUT_DEBOUNCE_MS
 * without a break. */
void inputs_sample(inputs_t *s, const bool closed[INPUTS], uint32_t now);
/* Use CLOSED: closed; OPEN: not closed; OFF, or another i: false. */
bool inputs_active(const inputs_t *s, int i);
const char *inputs_use_text(uint8_t use);   /* "off", "closed", "open" (anything else: "off") */

#endif
