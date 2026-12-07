/* test_slots.c — src/app/slots.c: the layout, the records, the loader's choice, and what the app
 * may write. Flash is a 512 KB buffer; programming only clears bits, as on the chip. Given a
 * file (a factory file from tools/cmm_image.py), it checks that slot A reads back intact. */
#include "slots.h"
#include "sha256.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t fl[FLASH_SIZE];
static int programs;
static uint32_t refuse_lo, refuse_hi;    /* writes in [lo, hi) change nothing and fail */
static bool lie;                         /* ... and with lie, change nothing but say they worked */
static bool prog(void *ctx, uint32_t addr, const void *d, size_t n)
{
    (void)ctx;
    assert(addr >= FLASH_ADDR && addr - FLASH_ADDR + n <= FLASH_SIZE && n % 4 == 0);
    programs++;
    if (addr >= refuse_lo && addr < refuse_hi) return lie;
    const uint8_t *b = d;
    for (size_t i = 0; i < n; i++) fl[addr - FLASH_ADDR + i] &= b[i];
    return true;
}
static void refuse(uint32_t lo, uint32_t hi) { refuse_lo = lo; refuse_hi = hi; }
static const flash_io_t io = {fl, NULL, prog, NULL};
static uint8_t *p(uint32_t addr) { return fl + (addr - FLASH_ADDR); }
static uint32_t w(uint32_t addr) { uint32_t v; memcpy(&v, p(addr), 4); return v; }
static void blank(void) { memset(fl, 0xFF, sizeof fl); programs = 0; }

/* An image of size bytes in slot s, linked for `link`, with its identity block. */
static void image(int s, uint32_t link, uint32_t size, uint8_t fill)
{
    uint8_t *b = p(slot_addr(s));
    memset(b, fill, size);
    fw_id_t id = {FW_ID_MAGIC_APP, link, "test-1", link + size};
    memcpy(b + FW_ID_OFFSET, &id, sizeof id);
}
/* Slot s's record over its first size bytes: seq, attempts used, confirmed, dropped. */
static void record(int s, uint32_t seq, uint32_t size, int used, bool confirmed, bool dropped)
{
    uint8_t *r = p(slot_rec_addr(s));
    memset(r, 0xFF, 16 * 1024);
    slot_rec_t rec = {SLOT_MAGIC, seq, size, {0}, "test-1"};
    sha256_t c;
    sha256_init(&c);
    sha256_update(&c, p(slot_addr(s)), size);
    sha256_final(&c, rec.sha);
    memcpy(r, &rec, sizeof rec);
    for (int i = 0; i < used; i++) memset(r + SLOT_FLAGS + 4 * i, 0, 4);
    if (confirmed) memset(r + SLOT_CONFIRMED, 0, 4);
    if (dropped) memset(r + SLOT_DROPPED, 0, 4);
}

static void factory(const char *path)
{
    FILE *f = fopen(path, "rb");
    assert(f);
    blank();
    size_t n = fread(fl, 1, sizeof fl, f);
    fclose(f);
    assert(n > slot_addr(0) - FLASH_ADDR);
    slot_info_t in;
    slots_read(&io, 0, true, &in);
    assert(in.recorded && in.intact && in.confirmed && in.rec.seq == 1 && in.tries_left == SLOT_TRIES && !in.dropped);
    slots_read(&io, 1, true, &in);
    assert(!in.recorded);
    slots_choice_t c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL && programs == 0);
    printf("factory file ok\n");
}

int main(int argc, char **argv)
{
    if (argc > 1) { factory(argv[1]); return 0; }

    /* the layout */
    assert(sizeof(slot_rec_t) == 68 && sizeof(fw_id_t) == 36);
    assert(slot_addr(0) == 0x0800C000u && slot_addr(1) == 0x08040000u && slot_addr(2) == 0);
    assert(slot_size(0) == 208u * 1024u && slot_size(1) == 256u * 1024u && slot_size(-1) == 0);
    assert(slot_rec_addr(0) == 0x08004000u && slot_rec_addr(1) == 0x08008000u);
    assert(slot_rec_sector(0) == 1 && slot_rec_sector(1) == 2);
    assert(slot_first_sector(0) == 3 && slot_last_sector(0) == 5);
    assert(slot_first_sector(1) == 6 && slot_last_sector(1) == 7);
    assert(sector_addr(0) == FLASH_ADDR && sector_addr(3) == 0x0800C000u && sector_addr(6) == 0x08040000u);
    assert(sector_size(0) == 16u * 1024u && sector_size(4) == 64u * 1024u && sector_size(7) == 128u * 1024u);
    assert(sector_size(8) == 0 && sector_addr(-1) == 0);
    assert(sector_size(3) + sector_size(4) + sector_size(5) == slot_size(0));
    assert(sector_size(6) + sector_size(7) == slot_size(1));
    assert(sector_addr(slot_rec_sector(0)) == slot_rec_addr(0) && sector_addr(slot_rec_sector(1)) == slot_rec_addr(1));
    assert(slot_of_addr(0x0800C000u) == 0 && slot_of_addr(0x08040000u) == 1 && slot_of_addr(FLASH_ADDR) == -1);

    /* versions: always 24 bytes, as in a record or an identity block */
    char v[24];
    memset(v, 0, sizeof v); strcpy(v, "2026.49.0"); assert(slots_version_ok(v));
    memset(v, 0, sizeof v); strcpy(v, "abc1234-dirty"); assert(slots_version_ok(v));
    memset(v, 0, sizeof v); assert(!slots_version_ok(v));                       /* empty */
    memset(v, 'a', sizeof v); assert(!slots_version_ok(v));                     /* no NUL */
    memset(v, 0, sizeof v); strcpy(v, "a\"b"); assert(!slots_version_ok(v));    /* not allowed */
    memset(v, 0, sizeof v); strcpy(v, "ab"); v[5] = 'x'; assert(!slots_version_ok(v));   /* not NUL-padded */

    /* reading: blank, good, and each way a record or an image fails */
    slot_info_t in;
    blank();
    slots_read(&io, 0, true, &in);
    assert(!in.recorded && !in.intact && !in.confirmed && in.tries_left == 0);
    image(0, slot_addr(0), 4096, 0x5A);
    record(0, 1, 4096, 1, false, false);
    slots_read(&io, 0, false, &in);
    assert(in.recorded && !in.checked && !in.intact && in.rec.seq == 1 && in.tries_left == 2);
    assert(!in.confirmed && !in.dropped);
    slots_read(&io, 0, true, &in);
    assert(in.checked && in.intact);
    p(slot_addr(0))[4095] ^= 1;                                     /* one bit of the image */
    slots_read(&io, 0, true, &in); assert(in.recorded && !in.intact);
    image(0, slot_addr(1), 4096, 0x5A); record(0, 1, 4096, 0, true, false);    /* linked for B */
    slots_read(&io, 0, true, &in); assert(in.recorded && !in.intact);
    image(0, slot_addr(0), 4096, 0x5A); p(slot_addr(0))[FW_ID_OFFSET] = 'X';     /* not an app */
    record(0, 1, 4096, 0, true, false);
    slots_read(&io, 0, true, &in); assert(!in.intact);
    image(0, slot_addr(0), 4096, 0x5A); record(0, 1, 4092, 0, true, false);     /* a size the identity block doesn't say */
    slots_read(&io, 0, true, &in); assert(in.recorded && !in.intact);
    image(0, slot_addr(0), 4096, 0x5A);
    record(0, 1, SLOT_IMAGE_MIN - 4, 0, true, false); slots_read(&io, 0, false, &in); assert(!in.recorded);
    record(0, 1, slot_size(0) + 4, 0, true, false); slots_read(&io, 0, false, &in); assert(!in.recorded);
    record(0, 1, 4096, 0, true, false);
    memset(p(slot_rec_addr(0)), 0xFF, 4);                          /* cut short before its magic */
    slots_read(&io, 0, false, &in); assert(!in.recorded);
    record(0, 1, 4096, 0, true, false);
    memset(p(slot_rec_addr(0)) + 44, '"', 1);                       /* a version that isn't allowed */
    slots_read(&io, 0, false, &in); assert(!in.recorded);
    record(0, 1, 4096, 3, false, true);
    slots_read(&io, 0, false, &in); assert(in.recorded && in.tries_left == 0 && in.dropped && !in.confirmed);

    /* the choice: nothing; one confirmed slot */
    blank();
    slots_choice_t c = slots_choose(&io, 0);
    assert(c.slot == -1 && c.how == START_NONE && programs == 0);
    image(0, slot_addr(0), 4096, 0x11); record(0, 1, 4096, 0, true, false);
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL && !c.reset_crashes && programs == 0);
    /* a newer image on trial in B: 3 starts, an attempt written before each, then A again */
    image(1, slot_addr(1), 8192, 0x22); record(1, 2, 8192, 0, false, false);
    for (int i = 0; i < SLOT_TRIES; i++) {
        c = slots_choose(&io, 0);
        assert(c.slot == 1 && c.how == START_TRIAL);
        assert(w(slot_rec_addr(1) + SLOT_FLAGS + 4u * (uint32_t)i) == 0);
    }
    assert(w(slot_rec_addr(1) + SLOT_CONFIRMED) == 0xFFFFFFFFu);
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL);
    /* confirmed, B stays, and nothing is written */
    record(1, 2, 8192, 1, true, false);
    programs = 0;
    c = slots_choose(&io, 0);
    assert(c.slot == 1 && c.how == START_NORMAL && programs == 0);
    /* the crash limit: 4 keep B; 5 drop it and start A, and the count starts again */
    c = slots_choose(&io, SLOT_CRASH_LIMIT - 1);
    assert(c.slot == 1 && c.how == START_NORMAL && !c.reset_crashes);
    c = slots_choose(&io, SLOT_CRASH_LIMIT);
    assert(c.slot == 0 && c.how == START_FALLBACK && c.reset_crashes && w(slot_rec_addr(1) + SLOT_DROPPED) == 0);
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL);
    /* the crash limit with no other usable slot: no drop */
    blank();
    image(0, slot_addr(0), 4096, 0x11); record(0, 1, 4096, 0, true, false);
    c = slots_choose(&io, 9);
    assert(c.slot == 0 && c.how == START_NORMAL && programs == 0);
    /* a fallback to a slot on trial uses one of its attempts */
    record(0, 1, 4096, 1, false, false);
    image(1, slot_addr(1), 4096, 0x33); record(1, 2, 4096, 0, true, false);
    c = slots_choose(&io, SLOT_CRASH_LIMIT);
    assert(c.slot == 0 && c.how == START_FALLBACK && w(slot_rec_addr(1) + SLOT_DROPPED) == 0);
    assert(w(slot_rec_addr(0) + SLOT_FLAGS + 4) == 0 && w(slot_rec_addr(0) + SLOT_FLAGS + 8) == 0xFFFFFFFFu);
    /* a newer image that doesn't check out: the older one, and nothing written to the newer */
    blank();
    image(0, slot_addr(0), 4096, 0x11); record(0, 1, 4096, 0, true, false);
    image(1, slot_addr(1), 4096, 0x22); record(1, 2, 4096, 0, false, false);
    p(slot_addr(1))[100] ^= 0xFF;
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL && w(slot_rec_addr(1) + SLOT_FLAGS) == 0xFFFFFFFFu);
    /* the last resort: nothing usable, so the newest intact image; nothing written */
    blank();
    image(0, slot_addr(0), 4096, 0x11); record(0, 1, 4096, 0, true, true);
    image(1, slot_addr(1), 4096, 0x22); record(1, 2, 4096, 3, false, false);
    programs = 0;
    c = slots_choose(&io, 0);
    assert(c.slot == 1 && c.how == START_LAST_RESORT && programs == 0);
    p(slot_addr(1))[100] ^= 0xFF;                                   /* B damaged too: A */
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_LAST_RESORT);
    p(slot_addr(0))[100] ^= 0xFF;                                   /* both: nothing */
    c = slots_choose(&io, 0);
    assert(c.slot == -1 && c.how == START_NONE);

    /* attempt words written out of order (word 1, not word 0): the first blank word is used, and
     * the slot gets just the attempts it has left, here 2 */
    const uint32_t ra = slot_rec_addr(0), rb = slot_rec_addr(1);
    blank();
    image(0, slot_addr(0), 4096, 0x11); record(0, 1, 4096, 0, true, false);
    image(1, slot_addr(1), 4096, 0x22); record(1, 2, 4096, 0, false, false);
    memset(p(rb + SLOT_FLAGS + 4), 0, 4);
    c = slots_choose(&io, 0);
    assert(c.slot == 1 && c.how == START_TRIAL && w(rb + SLOT_FLAGS) == 0 && w(rb + SLOT_FLAGS + 8) == 0xFFFFFFFFu);
    c = slots_choose(&io, 0);
    assert(c.slot == 1 && c.how == START_TRIAL && w(rb + SLOT_FLAGS + 8) == 0);
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL);
    /* an attempt that doesn't write (the flash refuses it, or says it took it and didn't): no
     * trial this start; the confirmed slot starts, and B's attempts are as they were */
    record(1, 2, 4096, 0, false, false);
    refuse(rb, rb + 16 * 1024);
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL && !c.reset_crashes && w(rb + SLOT_FLAGS) == 0xFFFFFFFFu);
    lie = true;
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL && w(rb + SLOT_FLAGS) == 0xFFFFFFFFu);
    lie = false;
    /* ... with the other slot on trial too: that one, its attempt written */
    record(0, 1, 4096, 0, false, false);
    c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_TRIAL && w(ra + SLOT_FLAGS) == 0);
    /* ... with nothing else usable: the last resort, the newest intact (B), not on trial */
    record(0, 1, 4096, 0, true, true);
    c = slots_choose(&io, 0);
    assert(c.slot == 1 && c.how == START_LAST_RESORT && w(rb + SLOT_FLAGS) == 0xFFFFFFFFu);
    refuse(0, 0);
    /* a slot on trial isn't dropped by the crash limit: its attempts run out instead */
    record(0, 1, 4096, 0, true, false);
    c = slots_choose(&io, 9);
    assert(c.slot == 1 && c.how == START_TRIAL && !c.reset_crashes && w(rb + SLOT_FLAGS) == 0);
    assert(w(rb + SLOT_DROPPED) == 0xFFFFFFFFu && w(ra + SLOT_DROPPED) == 0xFFFFFFFFu);
    /* the crash limit with the other slot dropped, or damaged: no fallback, nothing written */
    record(0, 1, 4096, 0, true, true);
    record(1, 2, 4096, 0, true, false);
    programs = 0;
    c = slots_choose(&io, SLOT_CRASH_LIMIT);
    assert(c.slot == 1 && c.how == START_NORMAL && !c.reset_crashes && programs == 0);
    record(0, 1, 4096, 0, true, false);
    p(slot_addr(0))[100] ^= 0xFF;
    c = slots_choose(&io, SLOT_CRASH_LIMIT);
    assert(c.slot == 1 && c.how == START_NORMAL && !c.reset_crashes && programs == 0);
    p(slot_addr(0))[100] ^= 0xFF;
    /* the crash limit, falling back to a slot on trial whose attempt doesn't write: B is dropped
     * and nothing usable is left, so the last resort (B, the newest) */
    record(0, 1, 4096, 0, false, false);
    refuse(ra, ra + 16 * 1024);
    c = slots_choose(&io, SLOT_CRASH_LIMIT);
    assert(c.slot == 1 && c.how == START_LAST_RESORT && !c.reset_crashes);
    assert(w(rb + SLOT_DROPPED) == 0 && w(ra + SLOT_FLAGS) == 0xFFFFFFFFu);
    /* ... and if B's dropped word doesn't write either: B, as before */
    record(1, 2, 4096, 0, true, false);
    refuse(FLASH_ADDR, FLASH_ADDR + FLASH_SIZE);
    c = slots_choose(&io, SLOT_CRASH_LIMIT);
    assert(c.slot == 1 && c.how == START_NORMAL && !c.reset_crashes && w(rb + SLOT_DROPPED) == 0xFFFFFFFFu);
    refuse(0, 0);

    /* what the app may write */
    for (int s = 0; s < FLASH_SECTORS; s++) {
        assert(slots_may_erase(0, s) == (s == 2 || s == 6 || s == 7));
        assert(slots_may_erase(1, s) == (s == 1 || s == 3 || s == 4 || s == 5));
    }
    assert(!slots_may_erase(-1, 6) && !slots_may_erase(2, 6));
    assert(slots_may_program(0, slot_addr(1), 1024) && slots_may_program(0, slot_addr(1) + slot_size(1) - 4, 4));
    assert(!slots_may_program(0, slot_addr(1) + slot_size(1) - 4, 8));         /* past slot B */
    assert(slots_may_program(0, slot_rec_addr(1), 68) && slots_may_program(0, slot_rec_addr(1) + 16 * 1024 - 4, 4));
    assert(slots_may_program(0, slot_rec_addr(0) + SLOT_CONFIRMED, 4) && slots_may_program(0, slot_rec_addr(0) + SLOT_DROPPED, 4));
    assert(!slots_may_program(0, slot_rec_addr(0), 4) && !slots_may_program(0, slot_rec_addr(0) + SLOT_DROPPED, 8));
    assert(!slots_may_program(0, slot_addr(0), 4) && !slots_may_program(0, FLASH_ADDR, 4));
    assert(!slots_may_program(0, slot_addr(1) + 2, 4) && !slots_may_program(0, slot_addr(1), 6));
    assert(!slots_may_program(0, slot_addr(1), 0) && !slots_may_program(0, 0xFFFFFFFCu, 8));
    assert(slots_may_program(1, slot_addr(0), 4) && !slots_may_program(1, slot_addr(1), 4));
    assert(!slots_may_program(-1, slot_addr(1), 4));
    printf("ok\n");
    return 0;
}
