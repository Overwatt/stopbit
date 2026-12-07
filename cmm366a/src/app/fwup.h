/* fwup.h — installing a new image over the network into the slot not running, and confirm and
 * rollback (docs/superpowers/specs/2026-12-07-cmm366a-loader-design.md, "Installing over the
 * network"). begin erases the spare slot a sector at a time, its record's first, each only
 * while the WiFi module is idle; the image is then written as it arrives, checked against its
 * signed hash and read back, and only then recorded (the record's magic last). Confirm and
 * rollback write one flag word each. Pure C: flash through flash_io_t (slots.h). */
#ifndef FWUP_H
#define FWUP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "sha256.h"
#include "slots.h"

#define FWUP_READY_MS 300000u    /* a slot begin erased waits this long for its image */
#define FWUP_STALL_MS 30000u     /* an image that stops arriving for this long is dropped */
#define FWUP_TRIAL_MS 180000u    /* an image on trial, not confirmed after this long up, restarts */

enum { FWUP_IDLE, FWUP_ERASE, FWUP_READY, FWUP_WRITE };
typedef enum {
    FWUP_OK, FWUP_MORE, FWUP_RELAY, FWUP_TRIAL, FWUP_BUSY, FWUP_NOT_READY, FWUP_TOO_BIG,
    FWUP_IDENTITY, FWUP_HASH, FWUP_READBACK, FWUP_FLASH, FWUP_NO_IMAGE, FWUP_NOT_CONFIRMED,
    FWUP_STALLED
} fwup_result_t;

typedef struct {
    const flash_io_t *io;
    int      running;            /* the slot this image runs from: 0 (A) or 1 (B) */
    int      state;              /* FWUP_IDLE, _ERASE, _READY, _WRITE */
    int      slot;               /* the other slot: being erased, ready, or being written */
    int      step;               /* ERASE: how many of its sectors are done (the record's first) */
    uint32_t t;                  /* READY: since; WRITE: the last bytes */
    uint32_t len, got;           /* WRITE: Content-Length, and the bytes taken */
    uint8_t  part[4];            /* WRITE: bytes short of a whole word */
    uint8_t  part_n;
    bool     id_ok;              /* WRITE: the identity block checked out */
    uint8_t  want[32];           /* WRITE: X-Body-SHA256 */
    sha256_t sha;
    slot_info_t info[SLOT_COUNT];   /* both slots, checked: at init and after each change */
} fwup_t;

void fwup_init(fwup_t *u, const flash_io_t *io, int running);
/* POST /install/begin. RELAY while the relay is on; TRIAL while the running image is
 * unconfirmed (the spare slot holds its fallback); BUSY during an erase or a write. Else OK and
 * ERASE (again, if already READY). */
fwup_result_t fwup_begin(fwup_t *u, bool relay_on);
/* Every main-loop pass. ERASE: erases the next sector if module_idle; READY after the last;
 * FLASH (and IDLE) if an erase fails. READY: IDLE after FWUP_READY_MS. WRITE: STALLED (and
 * IDLE) after FWUP_STALL_MS without bytes. Else OK. */
fwup_result_t fwup_poll(fwup_t *u, bool module_idle, uint32_t now);
/* POST /install's headers: len is Content-Length, want_hex X-Body-SHA256 (gate_check_mac checked
 * the MAC over it). NOT_READY unless READY; TOO_BIG past the slot or SLOT_IMAGE_MAX; IDENTITY
 * below SLOT_IMAGE_MIN; HASH if want_hex isn't 64 hex. A refusal leaves READY as it was. */
fwup_result_t fwup_start(fwup_t *u, uint32_t len, const char *want_hex, uint32_t now);
/* The body as it arrives (bytes past len are ignored). MORE until all of it is in. Then OK:
 * written, its hash right, read back right, recorded (state IDLE). Any failure: its result,
 * state IDLE, the slot left without a record. */
fwup_result_t fwup_write(fwup_t *u, const uint8_t *d, size_t n, uint32_t now);
void fwup_abort(fwup_t *u);              /* the client went: a WRITE is dropped */
fwup_result_t fwup_confirm(fwup_t *u);
/* sha_hex: the other slot's SHA-256. BUSY during an install; RELAY while the relay is on;
 * NO_IMAGE unless the other slot is intact with that hash; NOT_CONFIRMED if it was never
 * confirmed or was dropped. OK: the running slot is dropped, so the loader starts the other. */
fwup_result_t fwup_rollback(fwup_t *u, const char *sha_hex, bool relay_on);
/* Whether to restart now, so the loader counts another attempt: up_ms is at least FWUP_TRIAL_MS,
 * the running slot is unconfirmed, and the loader started it under its attempts (start_how
 * START_TRIAL, or START_FALLBACK onto it). Never for START_LAST_RESORT or an unknown start (any
 * other value): a restart then wouldn't move the unit on. A new image that starts but can't be
 * reached so goes back to the old one by itself. The caller holds the restart while the relay
 * is on. */
bool fwup_trial_due(const fwup_t *u, int start_how, uint32_t up_ms);
const char *fwup_text(fwup_result_t r);  /* a sentence for an error reply */
int fwup_http(fwup_result_t r);          /* its HTTP status: 400, 404, 409, 413 or 500 (200 for OK) */
/* GET /api/library: {"spaces":2,"job":"idle|erase|ready|install","percent":N,"images":[...]},
 * one entry per intact slot. The length, or 0 if it doesn't fit. */
size_t fwup_library_json(const fwup_t *u, char *out, size_t cap);
/* /status's "slots": [{"valid","seq","version","confirmed","tries","dropped"} x 2]. */
size_t fwup_slots_json(const fwup_t *u, char *out, size_t cap);
#endif
