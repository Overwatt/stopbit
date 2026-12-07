/* fwup.c — see fwup.h. */
#include "fwup.h"
#include <stdio.h>
#include <string.h>
#include "signreq.h"

static const uint8_t *at(const fwup_t *u, uint32_t addr) { return u->io->flash + (addr - FLASH_ADDR); }

static void refresh(fwup_t *u)
{
    for (int s = 0; s < SLOT_COUNT; s++) slots_read(u->io, s, true, &u->info[s]);
}

void fwup_init(fwup_t *u, const flash_io_t *io, int running)
{
    memset(u, 0, sizeof *u);
    u->io = io;
    u->running = running;
    u->slot = 1 - running;
    refresh(u);
}

/* begin's sectors, in order: the record's, then the image's. */
static int steps(const fwup_t *u) { return 2 + slot_last_sector(u->slot) - slot_first_sector(u->slot); }
static int step_sector(const fwup_t *u, int k)
{
    return k == 0 ? slot_rec_sector(u->slot) : slot_first_sector(u->slot) + k - 1;
}

fwup_result_t fwup_begin(fwup_t *u, bool relay_on)
{
    if (u->state == FWUP_ERASE || u->state == FWUP_WRITE) return FWUP_BUSY;
    if (relay_on) return FWUP_RELAY;
    if (u->running < 0 || u->running >= SLOT_COUNT || !u->info[u->running].confirmed) return FWUP_TRIAL;
    u->state = FWUP_ERASE;
    u->slot = 1 - u->running;
    u->step = 0;
    return FWUP_OK;
}

fwup_result_t fwup_poll(fwup_t *u, bool module_idle, uint32_t now)
{
    if (u->state == FWUP_ERASE && module_idle) {
        if (!u->io->erase(u->io->ctx, step_sector(u, u->step))) {
            u->state = FWUP_IDLE;
            refresh(u);
            return FWUP_FLASH;
        }
        if (u->step == 0) slots_read(u->io, u->slot, true, &u->info[u->slot]);   /* no record now */
        if (++u->step == steps(u)) { u->state = FWUP_READY; u->t = now; }
    } else if (u->state == FWUP_READY && now - u->t >= FWUP_READY_MS) {
        u->state = FWUP_IDLE;
    } else if (u->state == FWUP_WRITE && now - u->t >= FWUP_STALL_MS) {
        u->state = FWUP_IDLE;
        return FWUP_STALLED;
    }
    return FWUP_OK;
}

fwup_result_t fwup_start(fwup_t *u, uint32_t len, const char *want_hex, uint32_t now)
{
    if (u->state != FWUP_READY) return FWUP_NOT_READY;
    if (len > slot_size(u->slot) || len > SLOT_IMAGE_MAX) return FWUP_TOO_BIG;
    if (len < SLOT_IMAGE_MIN) return FWUP_IDENTITY;
    if (!want_hex || !signreq_unhex(want_hex, u->want, 32)) return FWUP_HASH;
    u->state = FWUP_WRITE;
    u->len = len;
    u->got = 0;
    u->part_n = 0;
    u->id_ok = false;
    u->t = now;
    sha256_init(&u->sha);
    return FWUP_OK;
}

static fwup_result_t fail(fwup_t *u, fwup_result_t r)
{
    u->state = FWUP_IDLE;
    return r;
}

/* The identity block, once programmed: an app for this slot, as long as Content-Length. */
static bool identity_ok(const fwup_t *u)
{
    fw_id_t id;
    memcpy(&id, at(u, slot_addr(u->slot) + FW_ID_OFFSET), sizeof id);
    return id.magic == FW_ID_MAGIC_APP && id.link_addr == slot_addr(u->slot) &&
           id.end - id.link_addr == u->len && slots_version_ok(id.version);
}

/* All of it is in: the hash, the read-back, then the record (its magic last). */
static fwup_result_t finish(fwup_t *u)
{
    uint8_t h[32];
    sha256_final(&u->sha, h);
    if (memcmp(h, u->want, 32)) return fail(u, FWUP_HASH);
    sha256_t c;
    sha256_init(&c);
    sha256_update(&c, at(u, slot_addr(u->slot)), u->len);
    sha256_final(&c, h);
    if (memcmp(h, u->want, 32)) return fail(u, FWUP_READBACK);
    slot_rec_t rec;
    memset(&rec, 0, sizeof rec);
    rec.magic = SLOT_MAGIC;
    for (int s = 0; s < SLOT_COUNT; s++)
        if (u->info[s].recorded && u->info[s].rec.seq > rec.seq) rec.seq = u->info[s].rec.seq;
    rec.seq++;
    rec.size = u->len;
    memcpy(rec.sha, h, 32);
    fw_id_t id;
    memcpy(&id, at(u, slot_addr(u->slot) + FW_ID_OFFSET), sizeof id);
    memcpy(rec.version, id.version, sizeof rec.version);
    uint32_t r = slot_rec_addr(u->slot);
    if (!u->io->program(u->io->ctx, r + 4, (const uint8_t *)&rec + 4, sizeof rec - 4) ||
        !u->io->program(u->io->ctx, r, &rec.magic, 4)) return fail(u, FWUP_FLASH);
    u->state = FWUP_IDLE;
    slots_read(u->io, u->slot, true, &u->info[u->slot]);   /* only the new slot changed */
    return u->info[u->slot].intact ? FWUP_OK : FWUP_READBACK;
}

fwup_result_t fwup_write(fwup_t *u, const uint8_t *d, size_t n, uint32_t now)
{
    if (u->state != FWUP_WRITE) return FWUP_NOT_READY;
    if (n > u->len - u->got) n = u->len - u->got;
    u->t = now;
    sha256_update(&u->sha, d, n);
    uint32_t base = slot_addr(u->slot);
    while (n) {
        if (u->part_n || n < 4) {                         /* bytes short of a word: gather them */
            size_t k = 4u - u->part_n < n ? 4u - u->part_n : n;
            memcpy(u->part + u->part_n, d, k);
            u->part_n = (uint8_t)(u->part_n + k);
            d += k; n -= k; u->got += (uint32_t)k;
            if (u->part_n == 4) {
                if (!u->io->program(u->io->ctx, base + u->got - 4, u->part, 4)) return fail(u, FWUP_FLASH);
                u->part_n = 0;
            }
        } else {                                          /* whole words, straight from d */
            size_t k = n & ~(size_t)3;
            if (!u->io->program(u->io->ctx, base + u->got, d, k)) return fail(u, FWUP_FLASH);
            d += k; n -= k; u->got += (uint32_t)k;
        }
        if (!u->id_ok && u->got - u->part_n >= FW_ID_OFFSET + sizeof(fw_id_t)) {
            if (!identity_ok(u)) return fail(u, FWUP_IDENTITY);
            u->id_ok = true;
        }
    }
    if (u->got < u->len) return FWUP_MORE;
    if (u->part_n) {                                      /* the last word, padded */
        memset(u->part + u->part_n, 0xFF, 4u - u->part_n);
        if (!u->io->program(u->io->ctx, base + u->got - u->part_n, u->part, 4)) return fail(u, FWUP_FLASH);
        u->part_n = 0;
    }
    return finish(u);
}

void fwup_abort(fwup_t *u)
{
    if (u->state == FWUP_WRITE) u->state = FWUP_IDLE;
}

static bool zero_word(fwup_t *u, uint32_t addr)
{
    static const uint32_t z = 0;
    return u->io->program(u->io->ctx, addr, &z, 4);
}

fwup_result_t fwup_confirm(fwup_t *u)
{
    if (u->running < 0 || u->running >= SLOT_COUNT || !u->info[u->running].recorded) return FWUP_FLASH;
    if (u->info[u->running].confirmed) return FWUP_OK;
    if (!zero_word(u, slot_rec_addr(u->running) + SLOT_CONFIRMED)) return FWUP_FLASH;
    slots_read(u->io, u->running, true, &u->info[u->running]);
    return u->info[u->running].confirmed ? FWUP_OK : FWUP_FLASH;
}

fwup_result_t fwup_rollback(fwup_t *u, const char *sha_hex, bool relay_on)
{
    if (u->state == FWUP_ERASE || u->state == FWUP_WRITE) return FWUP_BUSY;
    if (relay_on) return FWUP_RELAY;
    if (u->running < 0 || u->running >= SLOT_COUNT) return FWUP_NO_IMAGE;
    int o = 1 - u->running;
    uint8_t want[32];
    if (!sha_hex || !signreq_unhex(sha_hex, want, 32) || !u->info[o].intact || memcmp(want, u->info[o].rec.sha, 32))
        return FWUP_NO_IMAGE;
    if (!u->info[o].confirmed || u->info[o].dropped) return FWUP_NOT_CONFIRMED;
    if (!zero_word(u, slot_rec_addr(u->running) + SLOT_DROPPED)) return FWUP_FLASH;
    slots_read(u->io, u->running, true, &u->info[u->running]);
    return FWUP_OK;
}

bool fwup_trial_due(const fwup_t *u, int start_how, uint32_t up_ms)
{
    if (u->running < 0 || u->running >= SLOT_COUNT || u->info[u->running].confirmed) return false;
    return (start_how == START_TRIAL || start_how == START_FALLBACK) && up_ms >= FWUP_TRIAL_MS;
}

const char *fwup_text(fwup_result_t r)
{
    switch (r) {
    case FWUP_OK:            return "ok";
    case FWUP_MORE:          return "more to come";
    case FWUP_RELAY:         return "The relay is on: an update restarts the unit, which releases it. Switch the relay off first.";
    case FWUP_TRIAL:         return "The running firmware is on trial: confirm it or roll back first.";
    case FWUP_BUSY:          return "An update is already under way.";
    case FWUP_NOT_READY:     return "Call /install/begin first.";
    case FWUP_TOO_BIG:       return "The image is larger than the slot.";
    case FWUP_IDENTITY:      return "Not a CMM366A app image for this slot.";
    case FWUP_HASH:          return "The image does not match its signed hash.";
    case FWUP_READBACK:      return "The image read back from flash does not match. Try again.";
    case FWUP_FLASH:         return "Writing the flash failed.";
    case FWUP_NO_IMAGE:      return "No kept firmware has that checksum.";
    case FWUP_NOT_CONFIRMED: return "That firmware was never confirmed, or was dropped: it can't be started again.";
    case FWUP_STALLED:       return "The image stopped arriving.";
    }
    return "error";
}

int fwup_http(fwup_result_t r)
{
    switch (r) {
    case FWUP_OK: case FWUP_MORE: return 200;
    case FWUP_RELAY: case FWUP_TRIAL: case FWUP_BUSY: case FWUP_NOT_READY: case FWUP_NOT_CONFIRMED: return 409;
    case FWUP_TOO_BIG: return 413;
    case FWUP_IDENTITY: case FWUP_HASH: case FWUP_STALLED: return 400;
    case FWUP_NO_IMAGE: return 404;
    default: return 500;
    }
}

static void hex(char out[65], const uint8_t d[32])
{
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { out[2 * i] = hx[d[i] >> 4]; out[2 * i + 1] = hx[d[i] & 15]; }
    out[64] = 0;
}

/* Moves *at past the n bytes snprintf just wrote there; false if they didn't fit in cap. */
static bool add(size_t cap, size_t *at, int n)
{
    if (n < 0 || (size_t)n >= cap - *at) return false;
    *at += (size_t)n;
    return true;
}

size_t fwup_library_json(const fwup_t *u, char *out, size_t cap)
{
    static const char *const JOB[] = {"idle", "erase", "ready", "install"};
    unsigned pct = u->state == FWUP_ERASE ? (unsigned)(u->step * 100 / steps(u))
                 : u->state == FWUP_WRITE && u->len ? (unsigned)((uint64_t)u->got * 100 / u->len) : 0;
    size_t at = 0;
    if (!cap || !add(cap, &at, snprintf(out, cap, "{\"spaces\":%d,\"job\":\"%s\",\"percent\":%u,\"images\":[",
                                        SLOT_COUNT, JOB[u->state & 3], pct))) return 0;
    bool first = true;
    for (int s = 0; s < SLOT_COUNT; s++) {
        const slot_info_t *i = &u->info[s];
        if (!i->intact) continue;
        char sha[65];
        hex(sha, i->rec.sha);
        if (!add(cap, &at, snprintf(out + at, cap - at,
                "%s{\"version\":\"%s\",\"size\":%lu,\"seq\":%lu,\"kept\":%s,\"tried\":%s,\"running\":%s,"
                "\"slot\":%d,\"sha\":\"%s\",\"dropped\":%s}",
                first ? "" : ",", i->rec.version, (unsigned long)i->rec.size, (unsigned long)i->rec.seq,
                i->confirmed ? "true" : "false", i->confirmed || i->tries_left < SLOT_TRIES ? "true" : "false",
                s == u->running ? "true" : "false", s, sha, i->dropped ? "true" : "false"))) return 0;
        first = false;
    }
    if (!add(cap, &at, snprintf(out + at, cap - at, "]}"))) return 0;
    return at;
}

size_t fwup_slots_json(const fwup_t *u, char *out, size_t cap)
{
    size_t at = 0;
    if (!cap || !add(cap, &at, snprintf(out, cap, "["))) return 0;
    for (int s = 0; s < SLOT_COUNT; s++) {
        const slot_info_t *i = &u->info[s];
        if (!add(cap, &at, snprintf(out + at, cap - at,
                "%s{\"valid\":%s,\"seq\":%lu,\"version\":\"%s\",\"confirmed\":%s,\"tries\":%d,\"dropped\":%s}",
                s ? "," : "", i->intact ? "true" : "false", (unsigned long)(i->recorded ? i->rec.seq : 0),
                i->recorded ? i->rec.version : "", i->confirmed ? "true" : "false", i->tries_left,
                i->dropped ? "true" : "false"))) return 0;
    }
    if (!add(cap, &at, snprintf(out + at, cap - at, "]"))) return 0;
    return at;
}
