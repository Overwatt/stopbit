/* slots.c — see slots.h. */
#include "slots.h"
#include <string.h>
#include "sha256.h"

static const uint32_t SECT[FLASH_SECTORS + 1] = {
    0x08000000u, 0x08004000u, 0x08008000u, 0x0800C000u, 0x08010000u,
    0x08020000u, 0x08040000u, 0x08060000u, 0x08080000u};

uint32_t sector_addr(int i) { return i >= 0 && i < FLASH_SECTORS ? SECT[i] : 0; }
uint32_t sector_size(int i) { return i >= 0 && i < FLASH_SECTORS ? SECT[i + 1] - SECT[i] : 0; }
uint32_t slot_addr(int s) { return s == 0 ? 0x0800C000u : s == 1 ? 0x08040000u : 0; }
uint32_t slot_size(int s) { return s == 0 ? 208u * 1024u : s == 1 ? 256u * 1024u : 0; }
uint32_t slot_rec_addr(int s) { return s == 0 ? 0x08004000u : s == 1 ? 0x08008000u : 0; }
int slot_rec_sector(int s) { return s == 0 ? 1 : s == 1 ? 2 : -1; }
int slot_first_sector(int s) { return s == 0 ? 3 : s == 1 ? 6 : -1; }
int slot_last_sector(int s) { return s == 0 ? 5 : s == 1 ? 7 : -1; }
int slot_of_addr(uint32_t a) { return a == slot_addr(0) ? 0 : a == slot_addr(1) ? 1 : -1; }

static const uint8_t *at(const flash_io_t *io, uint32_t addr) { return io->flash + (addr - FLASH_ADDR); }
static uint32_t word(const flash_io_t *io, uint32_t addr) { uint32_t w; memcpy(&w, at(io, addr), 4); return w; }

bool slots_version_ok(const char v[24])
{
    size_t n = 0;
    while (n < 24 && v[n]) n++;
    if (n == 0 || n > 23) return false;
    for (size_t i = 0; i < n; i++) {
        char c = v[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              c == '.' || c == '_' || c == '+' || c == '-')) return false;
    }
    for (size_t i = n; i < 24; i++) if (v[i]) return false;
    return true;
}

/* The image in slot s: an app linked for s, as long as the record says, with its SHA-256. */
static bool image_ok(const flash_io_t *io, int s, const slot_rec_t *rec)
{
    fw_id_t id;
    memcpy(&id, at(io, slot_addr(s) + FW_ID_OFFSET), sizeof id);
    if (id.magic != FW_ID_MAGIC_APP || id.link_addr != slot_addr(s) || id.end - id.link_addr != rec->size)
        return false;
    uint8_t h[32];
    sha256_t c;
    sha256_init(&c);
    sha256_update(&c, at(io, slot_addr(s)), rec->size);
    sha256_final(&c, h);
    return memcmp(h, rec->sha, 32) == 0;
}

void slots_read(const flash_io_t *io, int s, bool check, slot_info_t *out)
{
    memset(out, 0, sizeof *out);
    if (s < 0 || s >= SLOT_COUNT) return;
    uint32_t r = slot_rec_addr(s);
    memcpy(&out->rec, at(io, r), sizeof out->rec);
    out->recorded = out->rec.magic == SLOT_MAGIC && out->rec.size >= SLOT_IMAGE_MIN &&
                    out->rec.size <= slot_size(s) && slots_version_ok(out->rec.version);
    if (!out->recorded) return;
    int used = 0;
    for (uint32_t i = 0; i < SLOT_TRIES; i++) used += word(io, r + SLOT_FLAGS + 4u * i) != 0xFFFFFFFFu;
    out->tries_left = SLOT_TRIES - used;
    out->confirmed = word(io, r + SLOT_CONFIRMED) != 0xFFFFFFFFu;
    out->dropped = word(io, r + SLOT_DROPPED) != 0xFFFFFFFFu;
    if (check) {
        out->checked = true;
        out->intact = image_ok(io, s, &out->rec);
    }
}

static bool usable(const slot_info_t *i) { return i->recorded && !i->dropped && (i->confirmed || i->tries_left > 0); }

/* Writes a flag word to 0, then reads it back: false if it still reads blank (the write failed). */
static bool zero_word(const flash_io_t *io, uint32_t addr)
{
    static const uint32_t z = 0;
    if (io->program) io->program(io->ctx, addr, &z, 4);
    return word(io, addr) != 0xFFFFFFFFu;
}

/* Uses one of slot s's attempts: the first attempt word that reads blank, whichever it is. False
 * if that word still reads blank after the write, so this start would not be counted. */
static bool use_attempt(const flash_io_t *io, int s)
{
    for (uint32_t i = 0; i < SLOT_TRIES; i++) {
        uint32_t a = slot_rec_addr(s) + SLOT_FLAGS + 4u * i;
        if (word(io, a) == 0xFFFFFFFFu) return zero_word(io, a);
    }
    return false;
}

slots_choice_t slots_choose(const flash_io_t *io, uint32_t crashes)
{
    slots_choice_t c = {-1, START_NONE, false};
    slot_info_t in[SLOT_COUNT];
    for (int s = 0; s < SLOT_COUNT; s++) slots_read(io, s, false, &in[s]);
    int order[SLOT_COUNT] = {0, 1};                 /* newest first; a slot without a record last */
    if (in[1].recorded && (!in[0].recorded || in[1].rec.seq > in[0].rec.seq)) { order[0] = 1; order[1] = 0; }
    /* Each round that doesn't return takes a slot out (an attempt that didn't write), so there
     * are at most three. */
    for (;;) {
        c = (slots_choice_t){-1, START_NONE, false};
        for (int k = 0; k < SLOT_COUNT && c.slot < 0; k++) {
            int s = order[k];
            if (!usable(&in[s])) continue;
            if (!in[s].checked) slots_read(io, s, true, &in[s]);
            if (in[s].intact) c.slot = s;
        }
        if (c.slot < 0) break;
        int s = c.slot, o = 1 - s;
        c.how = in[s].confirmed ? START_NORMAL : START_TRIAL;
        if (in[s].confirmed && crashes >= SLOT_CRASH_LIMIT && usable(&in[o])) {
            if (!in[o].checked) slots_read(io, o, true, &in[o]);
            if (in[o].intact) {
                in[s].dropped = zero_word(io, slot_rec_addr(s) + SLOT_DROPPED);
                c.slot = s = o;
                c.how = START_FALLBACK;
                c.reset_crashes = true;
            }
        }
        if (in[s].confirmed || use_attempt(io, s)) return c;
        in[s].tries_left = 0;                      /* its attempt didn't write: not on trial this start */
    }
    for (int k = 0; k < SLOT_COUNT; k++) {           /* the last resort: the newest intact image */
        int s = order[k];
        if (!in[s].recorded) continue;
        if (!in[s].checked) slots_read(io, s, true, &in[s]);
        if (in[s].intact) { c.slot = s; c.how = START_LAST_RESORT; return c; }
    }
    return c;
}

bool slots_may_erase(int running, int sector)
{
    if (running < 0 || running >= SLOT_COUNT) return false;
    int o = 1 - running;
    return sector == slot_rec_sector(o) || (sector >= slot_first_sector(o) && sector <= slot_last_sector(o));
}

/* [a, a + n) lies within [lo, lo + len). */
static bool within(uint32_t a, size_t n, uint32_t lo, uint32_t len)
{
    return a >= lo && a - lo <= len && n <= len - (a - lo);
}

bool slots_may_program(int running, uint32_t addr, size_t n)
{
    if (running < 0 || running >= SLOT_COUNT || n == 0 || n % 4 || addr % 4) return false;
    int o = 1 - running;
    return within(addr, n, slot_rec_addr(o), sector_size(slot_rec_sector(o))) ||
           within(addr, n, slot_addr(o), slot_size(o)) ||
           within(addr, n, slot_rec_addr(running) + SLOT_FLAGS, SLOT_FLAGS_END - SLOT_FLAGS);
}
