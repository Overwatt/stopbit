/* test_fwup.c — src/app/fwup.c: begin's refusals and erases, the image written as it arrives,
 * its checks, the record, confirm, rollback, the JSON. Flash is a 512 KB buffer; programming
 * only clears bits, as on the chip. */
#include "fwup.h"
#include "sha256.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t fl[FLASH_SIZE];
static int erases[FLASH_SECTORS], fail_erase = -1;
static long flip_at = -1;                /* a flash offset whose programmed byte comes out wrong */
static bool fail_program;
static uint32_t fail_addr;               /* a program starting here fails */
static bool er(void *ctx, int s)
{
    (void)ctx;
    assert(s >= 0 && s < FLASH_SECTORS);
    if (s == fail_erase) return false;
    memset(fl + (sector_addr(s) - FLASH_ADDR), 0xFF, sector_size(s));
    erases[s]++;
    return true;
}
static bool pr(void *ctx, uint32_t addr, const void *d, size_t n)
{
    (void)ctx;
    assert(n % 4 == 0 && addr % 4 == 0 && addr >= FLASH_ADDR && addr - FLASH_ADDR + n <= FLASH_SIZE);
    if (fail_program || (fail_addr && addr == fail_addr)) return false;
    const uint8_t *b = d;
    for (size_t i = 0; i < n; i++) {
        long o = (long)(addr - FLASH_ADDR + i);
        fl[o] &= b[i];
        if (o == flip_at) fl[o] ^= 0x01;
    }
    return true;
}
static const flash_io_t io = {fl, er, pr, NULL};
static uint8_t *p(uint32_t a) { return fl + (a - FLASH_ADDR); }
static uint32_t w(uint32_t a) { uint32_t v; memcpy(&v, p(a), 4); return v; }
static bool starts(const char *s, const char *pre) { return !strncmp(s, pre, strlen(pre)); }
static bool ends(const char *s, const char *suf) { size_t a = strlen(s), b = strlen(suf); return a >= b && !strcmp(s + a - b, suf); }

static uint8_t img[SLOT_IMAGE_MAX + 256];
/* img: size bytes linked for slot s, version v. */
static void make(int s, uint32_t size, const char *v, uint8_t seed)
{
    for (uint32_t i = 0; i < size + 256; i++) img[i] = (uint8_t)(i * 31 + seed);
    fw_id_t id = {FW_ID_MAGIC_APP, slot_addr(s), {0}, slot_addr(s) + size};
    strncpy(id.version, v, sizeof id.version - 1);
    memcpy(img + FW_ID_OFFSET, &id, sizeof id);
}
static void hexof(const uint8_t *d, uint32_t n, char out[65])
{
    uint8_t h[32];
    sha256_t c;
    sha256_init(&c);
    sha256_update(&c, d, n);
    sha256_final(&c, h);
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", h[i]);
}
/* Slot s holds img's first size bytes under a record (seq, confirmed or not). */
static void installed(int s, uint32_t size, uint32_t seq, bool confirmed)
{
    memset(p(slot_rec_addr(s)), 0xFF, 16 * 1024);
    memcpy(p(slot_addr(s)), img, size);
    slot_rec_t rec = {SLOT_MAGIC, seq, size, {0}, {0}};
    sha256_t c;
    sha256_init(&c);
    sha256_update(&c, img, size);
    sha256_final(&c, rec.sha);
    fw_id_t id;
    memcpy(&id, img + FW_ID_OFFSET, sizeof id);
    memcpy(rec.version, id.version, sizeof rec.version);
    memcpy(p(slot_rec_addr(s)), &rec, sizeof rec);
    if (confirmed) memset(p(slot_rec_addr(s) + SLOT_CONFIRMED), 0, 4);
}
static void erase_all(fwup_t *u)          /* begin's erases, the module idle, at time 0 */
{
    for (int i = 0; i < 10 && u->state == FWUP_ERASE; i++) assert(fwup_poll(u, true, 0) == FWUP_OK);
    assert(u->state == FWUP_READY);
}
static fwup_result_t send(fwup_t *u, uint32_t size, size_t piece)   /* img, in pieces */
{
    char want[65];
    hexof(img, size, want);
    fwup_result_t r = fwup_start(u, size, want, 100);
    if (r != FWUP_OK) return r;
    for (uint32_t at = 0;;) {
        size_t k = size - at < piece ? size - at : piece;
        r = fwup_write(u, img + at, k, 200);
        at += (uint32_t)k;
        if (r != FWUP_MORE) return r;
        assert(at < size);
    }
}

int main(void)
{
    static fwup_t u;
    static char out[1024];
    memset(fl, 0xFF, sizeof fl);
    make(0, 5000, "old-1", 1);
    installed(0, 5000, 1, true);

    /* begin: refused with the relay on; then B's record is erased first, then its sectors,
     * each only while the module is idle */
    fwup_init(&u, &io, 0);
    assert(u.info[0].intact && u.info[0].confirmed && !u.info[1].recorded);
    assert(fwup_begin(&u, true) == FWUP_RELAY && u.state == FWUP_IDLE);
    assert(fwup_begin(&u, false) == FWUP_OK && u.state == FWUP_ERASE && u.slot == 1);
    assert(fwup_begin(&u, false) == FWUP_BUSY);
    assert(fwup_poll(&u, false, 0) == FWUP_OK && erases[2] == 0);              /* the module is busy */
    assert(fwup_poll(&u, true, 0) == FWUP_OK && erases[2] == 1 && erases[6] == 0);
    assert(fwup_poll(&u, true, 0) == FWUP_OK && erases[6] == 1 && u.state == FWUP_ERASE);
    assert(fwup_library_json(&u, out, sizeof out) && strstr(out, "\"job\":\"erase\",\"percent\":66,"));
    assert(fwup_poll(&u, true, 7) == FWUP_OK && erases[7] == 1 && u.state == FWUP_READY);
    for (int s = 0; s < FLASH_SECTORS; s++) assert(erases[s] == (s == 2 || s == 6 || s == 7));

    /* the image, in uneven pieces: written, checked, recorded (sequence 2, unconfirmed) */
    make(1, 9001, "new-2", 2);
    assert(send(&u, 9001, 777) == FWUP_OK && u.state == FWUP_IDLE);
    assert(!memcmp(p(slot_addr(1)), img, 9001));
    assert(p(slot_addr(1))[9001] == 0xFF && p(slot_addr(1))[9003] == 0xFF);   /* the last word, padded */
    assert(u.info[1].intact && u.info[1].rec.seq == 2 && !u.info[1].confirmed && u.info[1].tries_left == SLOT_TRIES);
    assert(!strcmp(u.info[1].rec.version, "new-2"));
    assert(fwup_library_json(&u, out, sizeof out));
    assert(starts(out, "{\"spaces\":2,\"job\":\"idle\",\"percent\":0,\"images\":[{\"version\":\"old-1\",\"size\":5000,"
                       "\"seq\":1,\"kept\":true,\"tried\":true,\"running\":true,\"slot\":0,\"sha\":\""));
    assert(strstr(out, "},{\"version\":\"new-2\",\"size\":9001,\"seq\":2,\"kept\":false,\"tried\":false,"
                       "\"running\":false,\"slot\":1,\"sha\":\""));
    assert(ends(out, "\",\"dropped\":false}]}"));
    assert(fwup_slots_json(&u, out, sizeof out));
    assert(!strcmp(out, "[{\"valid\":true,\"seq\":1,\"version\":\"old-1\",\"confirmed\":true,\"tries\":3,\"dropped\":false},"
                        "{\"valid\":true,\"seq\":2,\"version\":\"new-2\",\"confirmed\":false,\"tries\":3,\"dropped\":false}]"));
    assert(fwup_library_json(&u, out, 40) == 0 && fwup_slots_json(&u, out, 40) == 0);

    /* now running B, on trial: begin is refused until it is confirmed; confirm writes one word */
    fwup_init(&u, &io, 1);
    assert(fwup_begin(&u, false) == FWUP_TRIAL);
    /* ... and restarts after 3 minutes up while unconfirmed, if the loader started it under its
     * attempts (on trial, or a fallback onto it); never as the last resort or an unknown start */
    assert(FWUP_TRIAL_MS == 180000u);
    assert(!fwup_trial_due(&u, START_TRIAL, 179999u) && fwup_trial_due(&u, START_TRIAL, 180000u));
    assert(fwup_trial_due(&u, START_TRIAL, 0xFFFFFFFFu));
    assert(!fwup_trial_due(&u, START_FALLBACK, 179999u) && fwup_trial_due(&u, START_FALLBACK, 180000u));
    assert(!fwup_trial_due(&u, START_LAST_RESORT, 180000u) && !fwup_trial_due(&u, START_NORMAL, 180000u));
    assert(!fwup_trial_due(&u, START_NONE, 180000u) && !fwup_trial_due(&u, -1, 180000u) && !fwup_trial_due(&u, 9, 180000u));
    assert(fwup_confirm(&u) == FWUP_OK && w(slot_rec_addr(1) + SLOT_CONFIRMED) == 0 && u.info[1].confirmed);
    assert(fwup_confirm(&u) == FWUP_OK);
    assert(!fwup_trial_due(&u, START_TRIAL, 180000u) && !fwup_trial_due(&u, START_FALLBACK, 180000u));   /* confirmed */

    /* rollback to A: the running slot is dropped, and the loader then starts A */
    char sha_a[65], sha_b[65];
    make(0, 5000, "old-1", 1); hexof(img, 5000, sha_a);
    make(1, 9001, "new-2", 2); hexof(img, 9001, sha_b);
    assert(fwup_rollback(&u, sha_b, false) == FWUP_NO_IMAGE);                   /* the running one's */
    assert(fwup_rollback(&u, "00", false) == FWUP_NO_IMAGE);
    assert(fwup_rollback(&u, sha_a, true) == FWUP_RELAY);
    assert(fwup_rollback(&u, sha_a, false) == FWUP_OK && w(slot_rec_addr(1) + SLOT_DROPPED) == 0 && u.info[1].dropped);
    slots_choice_t c = slots_choose(&io, 0);
    assert(c.slot == 0 && c.how == START_NORMAL);
    fwup_init(&u, &io, 0);
    assert(!fwup_trial_due(&u, START_FALLBACK, 180000u) && !fwup_trial_due(&u, START_NORMAL, 180000u));   /* A is kept */
    assert(fwup_rollback(&u, sha_b, false) == FWUP_NOT_CONFIRMED);              /* B was dropped */

    /* refused at the identity block: linked for A, not an app, a length it doesn't say */
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    make(0, 6000, "x-3", 3);
    assert(send(&u, 6000, 1024) == FWUP_IDENTITY && u.state == FWUP_IDLE);
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    make(1, 6000, "x-3", 3); memcpy(img + FW_ID_OFFSET, "XXXX", 4);
    assert(send(&u, 6000, 1024) == FWUP_IDENTITY);
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    make(1, 6000, "x-3", 3);
    char want[65];
    hexof(img, 6000, want);
    assert(fwup_start(&u, 6004, want, 0) == FWUP_OK);
    assert(fwup_write(&u, img, 1024, 0) == FWUP_IDENTITY);
    /* refused before any body: not ready; too big, too small, a hash that isn't hex (READY stays) */
    assert(fwup_start(&u, 6000, want, 0) == FWUP_NOT_READY);
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    assert(fwup_start(&u, SLOT_IMAGE_MAX + 4, want, 0) == FWUP_TOO_BIG && u.state == FWUP_READY);
    assert(fwup_start(&u, SLOT_IMAGE_MIN - 4, want, 0) == FWUP_IDENTITY && u.state == FWUP_READY);
    assert(fwup_start(&u, 6000, "zz", 0) == FWUP_HASH && u.state == FWUP_READY);
    /* a body that doesn't match its signed hash */
    char other[65];
    strcpy(other, want);
    other[0] = other[0] == '0' ? '1' : '0';
    assert(fwup_start(&u, 6000, other, 0) == FWUP_OK);
    assert(fwup_write(&u, img, 6000, 0) == FWUP_HASH && u.state == FWUP_IDLE);
    /* flash that reads back wrong */
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    flip_at = (long)(slot_addr(1) - FLASH_ADDR) + 3000;
    assert(send(&u, 6000, 6000) == FWUP_READBACK && u.state == FWUP_IDLE);
    flip_at = -1;
    /* a program that fails; the record's magic, written last, failing: no record */
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    fail_program = true;
    assert(send(&u, 6000, 6000) == FWUP_FLASH && u.state == FWUP_IDLE);
    fail_program = false;
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    fail_addr = slot_rec_addr(1);
    assert(send(&u, 6000, 6000) == FWUP_FLASH);
    fail_addr = 0;
    assert(w(slot_rec_addr(1) + 4) == 2 && w(slot_rec_addr(1)) == 0xFFFFFFFFu);
    slot_info_t in;
    slots_read(&io, 1, true, &in);
    assert(!in.recorded);
    /* an erase that fails: IDLE */
    fail_erase = 7;
    assert(fwup_begin(&u, false) == FWUP_OK);
    assert(fwup_poll(&u, true, 0) == FWUP_OK && fwup_poll(&u, true, 0) == FWUP_OK);
    assert(fwup_poll(&u, true, 0) == FWUP_FLASH && u.state == FWUP_IDLE);
    fail_erase = -1;
    /* a ready slot waits 5 minutes; a write that stalls 30 s is dropped; so is one whose client went */
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    assert(fwup_poll(&u, true, FWUP_READY_MS - 1) == FWUP_OK && u.state == FWUP_READY);
    assert(fwup_poll(&u, true, FWUP_READY_MS) == FWUP_OK && u.state == FWUP_IDLE);
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    assert(fwup_start(&u, 6000, want, 1000) == FWUP_OK && fwup_write(&u, img, 100, 1000) == FWUP_MORE);
    assert(fwup_poll(&u, true, 1000 + FWUP_STALL_MS - 1) == FWUP_OK && u.state == FWUP_WRITE);
    assert(fwup_poll(&u, true, 1000 + FWUP_STALL_MS) == FWUP_STALLED && u.state == FWUP_IDLE);
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    assert(fwup_start(&u, 6000, want, 0) == FWUP_OK);
    assert(fwup_library_json(&u, out, sizeof out) && strstr(out, "\"job\":\"install\",\"percent\":0,"));
    fwup_abort(&u);
    assert(u.state == FWUP_IDLE);
    /* a whole install, in one piece with bytes past its end: they are ignored */
    assert(fwup_begin(&u, false) == FWUP_OK); erase_all(&u);
    assert(fwup_start(&u, 6000, want, 0) == FWUP_OK);
    assert(fwup_write(&u, img, 6100, 0) == FWUP_OK && u.info[1].intact && u.info[1].rec.seq == 2);

    /* the replies' wording and status */
    assert(fwup_http(FWUP_OK) == 200);
    assert(fwup_http(FWUP_RELAY) == 409 && fwup_http(FWUP_TRIAL) == 409 && fwup_http(FWUP_BUSY) == 409);
    assert(fwup_http(FWUP_NOT_READY) == 409 && fwup_http(FWUP_NOT_CONFIRMED) == 409);
    assert(fwup_http(FWUP_TOO_BIG) == 413 && fwup_http(FWUP_IDENTITY) == 400);
    assert(fwup_http(FWUP_HASH) == 400 && fwup_http(FWUP_STALLED) == 400);
    assert(fwup_http(FWUP_NO_IMAGE) == 404 && fwup_http(FWUP_READBACK) == 500 && fwup_http(FWUP_FLASH) == 500);
    for (int r = FWUP_RELAY; r <= FWUP_STALLED; r++) assert(strlen(fwup_text((fwup_result_t)r)) > 10);
    printf("ok\n");
    return 0;
}
