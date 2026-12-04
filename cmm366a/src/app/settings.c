/* settings.c — see settings.h. Slot A at 0x000, slot B at 0x400 (CFG_SLOT_SIZE each). The
 * watchdog is fed inside eeprom.c, after each page written and every 256 bytes read. */
#include "settings.h"
#include <string.h>
#include "eeprom.h"
#include "wipe.h"

static uint8_t slot_a[CFG_SLOT_SIZE], slot_b[CFG_SLOT_SIZE];   /* static: 2 KB is too much stack */
static int in_use = -1;                                        /* 0 = A, 1 = B, -1 = none known */
static uint32_t seq;

uint32_t settings_seq(void) { return in_use < 0 ? 0 : seq; }

static bool read_slots(void)
{
    return eeprom_read(0, slot_a, CFG_SLOT_SIZE) && eeprom_read(CFG_SLOT_SIZE, slot_b, CFG_SLOT_SIZE);
}
static void wipe_slots(void)                                   /* they held the WiFi password */
{
    wipe(slot_a, sizeof slot_a);
    wipe(slot_b, sizeof slot_b);
}

/* Stock firmware's layout: a header 55 AA FF 55 AA at 0x001 (absolute; see NOTES.md). */
static bool stock_layout(void) {
    static const uint8_t hdr[5] = {0x55, 0xAA, 0xFF, 0x55, 0xAA};
    return memcmp(slot_a + 1, hdr, sizeof hdr) == 0;
}

/* To 0xFF, top down: the first page goes last. For stock's layout that page holds the header, so
 * an erase that fails part way leaves it, and the next start erases again (stock's WiFi key at
 * 0x038/0x058 included). */
static bool erase_range(uint16_t from, uint16_t to) {
    uint8_t ff[EEPROM_PAGE];
    memset(ff, 0xFF, sizeof ff);
    for (uint32_t a = to; a > from; ) {
        a -= EEPROM_PAGE;
        if (!eeprom_write((uint16_t)a, ff, EEPROM_PAGE)) return false;
    }
    return true;
}

settings_origin_t settings_load(cfg_t *c) {
    if (!read_slots()) {
        wipe_slots();
        cfg_defaults(c);
        in_use = -1;
        return SETTINGS_READ_FAILED;
    }
    in_use = cfg_pick(slot_a, slot_b, c, &seq);
    bool stock = in_use < 0 && stock_layout();
    wipe_slots();
    if (in_use >= 0) return SETTINGS_LOADED;
    if (stock && erase_range(0, EEPROM_SIZE)) return SETTINGS_ERASED;
    return SETTINGS_DEFAULTS;
}

settings_save_t settings_save(const cfg_t *c) {
    int target = in_use == 0 ? 1 : 0;
    uint32_t next = seq + 1;
    if (in_use < 0) {               /* after a failed read or erase: a valid slot may still be there */
        bool ok = read_slots();
        if (ok) target = cfg_save_slot(slot_a, slot_b, &next);
        wipe_slots();
        if (!ok) return SETTINGS_SAVE_UNREAD;
    }
    uint16_t addr = (uint16_t)(target * CFG_SLOT_SIZE);
    cfg_encode(c, next, slot_a);                         /* slot_a doubles as the write buffer */
    bool ok = eeprom_write(addr, slot_a, CFG_SLOT_SIZE) && eeprom_read(addr, slot_b, CFG_SLOT_SIZE) &&
              memcmp(slot_a, slot_b, CFG_SLOT_SIZE) == 0;
    wipe_slots();
    if (!ok) return SETTINGS_SAVE_FAILED;
    in_use = target;
    seq = next;
    return SETTINGS_SAVED;
}

bool settings_erase(void) {
    in_use = -1;
    seq = 0;
    return erase_range(0, 2 * CFG_SLOT_SIZE);
}
