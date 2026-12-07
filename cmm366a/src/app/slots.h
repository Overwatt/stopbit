/* slots.h — the flash layout, the slot records, which slot the loader starts, and what the app
 * may write (docs/superpowers/specs/2026-12-07-cmm366a-loader-design.md). Pure C: flash is read
 * through a pointer to its contents and written through flash_io_t, so the host tests use a
 * buffer. The loader and the app share this file. */
#ifndef SLOTS_H
#define SLOTS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "fw_id.h"

#define FLASH_ADDR       0x08000000u
#define FLASH_SIZE       (512u * 1024u)
#define FLASH_SECTORS    8
#define SLOT_COUNT       2
#define SLOT_TRIES       3                /* starts an unconfirmed slot gets */
#define SLOT_CRASH_LIMIT 5                /* starts in a row without 30 s up before a fallback */
#define SLOT_MAGIC       0x4C534D43u      /* "CMSL" */
#define SLOT_IMAGE_MIN   1024u
#define SLOT_IMAGE_MAX   (208u * 1024u)   /* slot A's size: every image must fit it */
#define SLOT_FLAGS       128u             /* attempt[0..2] at 128, 132, 136 in the record's sector */
#define SLOT_CONFIRMED   140u
#define SLOT_DROPPED     144u
#define SLOT_FLAGS_END   148u

/* The backup registers (RTC BKPxR, kept through resets) the loader and the app share. */
#define BKP_BOOTS_A      0                /* the app's boot count, and its complement (proto_boots) */
#define BKP_BOOTS_B      1
#define BKP_REQ          2                /* BKP_DFU_MAGIC: the loader goes to the ROM's USB bootloader */
#define BKP_CRASHES      3                /* starts in a row that didn't reach 30 s up */
#define BKP_START        4                /* BKP_START_TAG | how << 8 | slot: the loader's choice */
#define BKP_CSR          5                /* RCC->CSR at this start: the loader clears the flags */
#define BKP_DFU_MAGIC    0xB007D0F0u
#define BKP_START_TAG    0xB0070000u

typedef struct {
    uint32_t magic, seq, size;
    uint8_t  sha[32];
    char     version[24];
} slot_rec_t;                             /* 68 bytes at the start of the record's sector */

typedef struct {
    bool       recorded;                  /* the record's magic, size and version check out */
    bool       checked;                   /* the image was checked against it */
    bool       intact;                    /* ... and matched: identity block, size, SHA-256 */
    bool       confirmed, dropped;
    int        tries_left;                /* SLOT_TRIES minus the attempts written */
    slot_rec_t rec;
} slot_info_t;

typedef struct {
    const uint8_t *flash;                 /* the chip's flash as it reads, from FLASH_ADDR */
    bool (*erase)(void *ctx, int sector);                                 /* NULL in the loader */
    bool (*program)(void *ctx, uint32_t addr, const void *d, size_t n);   /* n a multiple of 4 */
    void *ctx;
} flash_io_t;

uint32_t sector_addr(int sector);         /* 0 for a sector that doesn't exist */
uint32_t sector_size(int sector);
uint32_t slot_addr(int s);                /* the image: A 0x0800C000, B 0x08040000; 0 otherwise */
uint32_t slot_size(int s);                /* 208 KB, 256 KB */
uint32_t slot_rec_addr(int s);            /* 0x08004000, 0x08008000 */
int      slot_rec_sector(int s);          /* 1, 2 */
int      slot_first_sector(int s);        /* 3, 6 */
int      slot_last_sector(int s);         /* 5, 7 */
int      slot_of_addr(uint32_t link_addr);   /* 0, 1, or -1 */
/* 1 to 23 of [A-Za-z0-9._+-], then NULs to the end of the 24 bytes. */
bool     slots_version_ok(const char v[24]);

/* Reads slot s's record and flags; with check, also its image. */
void slots_read(const flash_io_t *io, int s, bool check, slot_info_t *out);

enum { START_NORMAL, START_TRIAL, START_FALLBACK, START_LAST_RESORT, START_NONE };
typedef struct {
    int  slot;                            /* -1: nothing intact */
    int  how;                             /* START_* */
    bool reset_crashes;                   /* a fallback: the crash count starts again */
} slots_choice_t;
/* The loader's choice at a start (the spec's "Choosing the slot"). crashes is the count before
 * this start. Writes the flags the choice needs (an attempt, or a dropped word) through io, and
 * reads each back. A slot on trial whose attempt still reads blank is not started on trial: the
 * choice is made again without it, down to the last resort. */
slots_choice_t slots_choose(const flash_io_t *io, uint32_t crashes);

/* What the app running from slot `running` may write. Erase: only the other slot's record
 * sector and image sectors. Program: those, and the running slot's flag words. */
bool slots_may_erase(int running, int sector);
bool slots_may_program(int running, uint32_t addr, size_t n);
#endif
