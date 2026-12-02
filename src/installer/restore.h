/* restore.h: the restore program, run from RAM over SWD (tools/restorerun.py). It writes saved
 * images back into the two external flash chips and, last, the internal flash, feeding the
 * watchdog all the while. The host puts up to RESTORE_CHUNK bytes of image at RESTORE_BUF and a
 * command in the mailbox; the program checks the CRC of what arrived, compares it with the flash
 * and, for a write, erases, writes and reads it back. Writing the internal flash restarts the chip. */
#ifndef RESTORE_H
#define RESTORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RESTORE_MAILBOX  0x3001FF00u
#define RESTORE_MAGIC    0x52545352u              /* "RSTR" */
#define RESTORE_BUF      0x24000000u              /* AXI SRAM below the program (0x24060000) */
#define RESTORE_CHUNK    0x40000u                 /* 256 KB */
#define RESTORE_EXT_SIZE 0x200000u                /* each GD25Q16 */
#define RESTORE_INT_SIZE 0x20000u                 /* the H750's one internal sector */

/* The mailbox. Offsets are fixed: the host's script writes and reads them by address. The host
 * sets the command's fields, then seq; the program sets result and diff, then done = seq. */
typedef struct {
    uint32_t magic;                 /* +0  RESTORE_MAGIC, set by the host */
    volatile uint32_t seq;          /* +4  */
    uint32_t cmd, dev, addr, len;   /* +8 +12 +16 +20 */
    uint32_t crc;                   /* +24 zlib CRC-32 of the len bytes at RESTORE_BUF */
    volatile uint32_t done;         /* +28 */
    volatile uint32_t result;       /* +32 RS_... */
    volatile uint32_t diff;         /* +36 bytes that differed before the command */
    volatile uint32_t id0, id1;     /* +40 +44 JEDEC IDs of the external chips */
    volatile uint32_t ready;        /* +48 RESTORE_MAGIC once the program is polling */
} restore_box_t;
_Static_assert(offsetof(restore_box_t, ready) == 48, "the host script uses these offsets");

enum { RC_COMPARE = 1, RC_WRITE, RC_INTERNAL };
enum { RD_EXT0, RD_EXT1, RD_INTERNAL };           /* QSPI-pin chip, SPI4 chip, internal flash */
enum { RS_OK, RS_ARGS, RS_CRC, RS_ERASE, RS_PROGRAM, RS_VERIFY };

typedef struct {
    void (*read)(int dev, uint32_t addr, void *dst, uint32_t len);
    bool (*erase)(int dev, uint32_t addr, uint32_t len);
    bool (*write)(int dev, uint32_t addr, const void *src, uint32_t len);
} restore_ops_t;

/* One command, pure but for ops (host-tested). RC_COMPARE: *diff = bytes of the flash that differ
 * from buf. RC_WRITE (external chips only): as compare, then, if any differ, erase, write and read
 * back. RC_INTERNAL: only checks; RS_OK means the caller may write the whole internal flash. */
uint32_t restore_cmd(const restore_ops_t *ops, uint32_t cmd, uint32_t dev, uint32_t addr, uint32_t len,
                     uint32_t crc, const uint8_t *buf, uint32_t *diff);

/* The network version (RESTORE_NET: the loader's network code, started from RAM by the loader's
 * POST /run) takes each piece as a signed POST /restore/<cmd>/<dev>/<addr hex>/<crc, 8 hex>, the
 * body being the piece. The path is signed, so its numbers are too. False if it is not that form. */
#define RESTORE_NET_BUF  0x24040000u              /* the program itself sits at 0x24000000 */
bool restore_parse(const char *path, uint32_t *cmd, uint32_t *dev, uint32_t *addr, uint32_t *crc);

/* The hardware (restore_hw.c): the chips, the internal flash read as memory, and the last step. */
extern const restore_ops_t restore_hw_ops;
void restore_internal(const uint8_t *img) __attribute__((noreturn));   /* writes RESTORE_INT_SIZE, restarts */

void restore_run(void);             /* never returns */
#endif
