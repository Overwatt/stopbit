/* The restore program's commands, apart from the hardware (restore.h). */
#include "restore.h"
#include "crc32.h"

static uint8_t s_piece[4096];

/* Bytes of the flash at addr..addr+len that differ from buf, read a piece at a time. */
static uint32_t differing(const restore_ops_t *ops, int dev, uint32_t addr, const uint8_t *buf, uint32_t len)
{
    uint32_t n = 0;
    for (uint32_t o = 0; o < len; o += sizeof s_piece) {
        uint32_t k = len - o < sizeof s_piece ? len - o : sizeof s_piece;
        ops->read(dev, addr + o, s_piece, k);
        for (uint32_t i = 0; i < k; i++) n += s_piece[i] != buf[o + i];
    }
    return n;
}

/* Digits of `base` up to the next '/' or the end, at most `max` of them, at least one; NULL if not. */
static const char *number(const char *p, unsigned base, unsigned max, uint32_t *v)
{
    unsigned n = 0;
    *v = 0;
    for (; *p && *p != '/'; p++, n++) {
        unsigned d = *p >= '0' && *p <= '9' ? (unsigned)(*p - '0')
                   : base == 16 && (*p | 32) >= 'a' && (*p | 32) <= 'f' ? (unsigned)((*p | 32) - 'a' + 10) : 99;
        if (d >= base || n == max) return NULL;
        *v = *v * base + d;
    }
    return n ? p : NULL;
}

bool restore_parse(const char *path, uint32_t *cmd, uint32_t *dev, uint32_t *addr, uint32_t *crc)
{
    const char *p = path;
    static const char head[] = "/restore/";
    for (const char *h = head; *h; h++, p++) if (*p != *h) return false;
    if (!(p = number(p, 10, 1, cmd)) || *p++ != '/') return false;
    if (!(p = number(p, 10, 1, dev)) || *p++ != '/') return false;
    if (!(p = number(p, 16, 8, addr)) || *p++ != '/') return false;
    const char *e = number(p, 16, 8, crc);
    return e && *e == 0 && e - p == 8;
}

uint32_t restore_cmd(const restore_ops_t *ops, uint32_t cmd, uint32_t dev, uint32_t addr, uint32_t len,
                     uint32_t crc, const uint8_t *buf, uint32_t *diff)
{
    *diff = 0;
    if (len == 0 || len > RESTORE_CHUNK) return RS_ARGS;
    if (dev == RD_INTERNAL) {
        if (addr > RESTORE_INT_SIZE || len > RESTORE_INT_SIZE - addr) return RS_ARGS;
        if (cmd == RC_INTERNAL && (addr != 0 || len != RESTORE_INT_SIZE)) return RS_ARGS;
        if (cmd != RC_COMPARE && cmd != RC_INTERNAL) return RS_ARGS;    /* never written in pieces */
    } else if (dev == RD_EXT0 || dev == RD_EXT1) {
        if (addr % 4096u || len % 4096u || addr > RESTORE_EXT_SIZE || len > RESTORE_EXT_SIZE - addr) return RS_ARGS;
        if (cmd != RC_COMPARE && cmd != RC_WRITE) return RS_ARGS;
    } else {
        return RS_ARGS;
    }
    if (crc32_update(0, buf, len) != crc) return RS_CRC;
    if (cmd == RC_INTERNAL) return RS_OK;
    *diff = differing(ops, (int)dev, addr, buf, len);
    if (cmd == RC_COMPARE || *diff == 0) return RS_OK;
    if (!ops->erase((int)dev, addr, len)) return RS_ERASE;
    if (!ops->write((int)dev, addr, buf, len)) return RS_PROGRAM;
    return differing(ops, (int)dev, addr, buf, len) ? RS_VERIFY : RS_OK;
}
