/* settings.h — the settings in the EEPROM: two slots (config.h's encoding), the newer valid one
 * wins; a save writes the other slot and reads it back. Blocking (a save takes about 0.3 to
 * 0.6 s; see eeprom.h): call at start-up and on a save only. */
#ifndef SETTINGS_H
#define SETTINGS_H
#include <stdbool.h>
#include "config.h"

typedef enum {
    SETTINGS_LOADED,      /* a valid slot */
    SETTINGS_DEFAULTS,    /* no valid slot: defaults */
    SETTINGS_ERASED,      /* stock's layout was found and erased: defaults */
    SETTINGS_READ_FAILED  /* the EEPROM didn't answer: defaults (nothing erased) */
} settings_origin_t;

typedef enum {
    SETTINGS_SAVED,
    SETTINGS_SAVE_FAILED,   /* the write or its read-back failed: the previous slot is intact */
    SETTINGS_SAVE_UNREAD    /* no slot was known to be in use (a failed read or erase before), and
                               the EEPROM couldn't be read to find the newest: nothing written */
} settings_save_t;

settings_origin_t settings_load(cfg_t *c);
/* Writes the slot after the one in use. With none known in use, both are read first, so the
 * save goes after the newest valid one and can't be shadowed by it at the next start. */
settings_save_t settings_save(const cfg_t *c);
/* Both slots to 0xFF: the next start uses defaults. Slot B goes first, then slot A. */
bool settings_erase(void);
uint32_t settings_seq(void);   /* the sequence number of the slot in use (0: none) */

#endif
