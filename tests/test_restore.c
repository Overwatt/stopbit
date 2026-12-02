/* The restore program's command logic (src/installer/restore_cmd.c) against a fake flash. */
#include "restore.h"
#include "crc32.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t F[3][RESTORE_EXT_SIZE];          /* devices 0 and 1, and the internal flash (first 128 KB) */
static int erases, writes, fail_erase, fail_write, corrupt;

static void f_read(int dev, uint32_t addr, void *dst, uint32_t len) { memcpy(dst, F[dev] + addr, len); }
static bool f_erase(int dev, uint32_t addr, uint32_t len)
{
    erases++;
    if (fail_erase) return false;
    memset(F[dev] + addr, 0xFF, len);
    return true;
}
static bool f_write(int dev, uint32_t addr, const void *src, uint32_t len)
{
    writes++;
    if (fail_write) return false;
    memcpy(F[dev] + addr, src, len);
    if (corrupt) F[dev][addr + len / 2] ^= 1;   /* a bit that did not take */
    return true;
}
static const restore_ops_t OPS = { f_read, f_erase, f_write };

static uint8_t buf[RESTORE_CHUNK];

static uint32_t go(uint32_t cmd, uint32_t dev, uint32_t addr, uint32_t len, uint32_t crc, uint32_t *diff)
{
    return restore_cmd(&OPS, cmd, dev, addr, len, crc, buf, diff);
}

int main(void)
{
    for (uint32_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(i * 7 + 3);
    uint32_t crc = crc32_update(0, buf, sizeof buf), diff = 99;
    memset(F, 0xFF, sizeof F);

    /* What arrived is checked first: a wrong CRC touches nothing. */
    assert(go(RC_WRITE, 1, 0, RESTORE_CHUNK, crc ^ 1, &diff) == RS_CRC);
    assert(erases == 0 && writes == 0);

    /* Compare: how many bytes differ, nothing written. */
    memcpy(F[0] + 0x40000, buf, sizeof buf);
    F[0][0x40000 + 5] ^= 0xFF; F[0][0x40000 + 70000] ^= 0x01;
    assert(go(RC_COMPARE, 0, 0x40000, RESTORE_CHUNK, crc, &diff) == RS_OK && diff == 2);
    assert(erases == 0 && writes == 0);

    /* Write: erase, write, read back; the flash then holds the chunk. */
    assert(go(RC_WRITE, 0, 0x40000, RESTORE_CHUNK, crc, &diff) == RS_OK && diff == 2);
    assert(erases == 1 && writes == 1 && !memcmp(F[0] + 0x40000, buf, sizeof buf));
    /* Already the same: nothing erased or written. */
    assert(go(RC_WRITE, 0, 0x40000, RESTORE_CHUNK, crc, &diff) == RS_OK && diff == 0);
    assert(erases == 1 && writes == 1);

    /* Failures say which step failed. */
    fail_erase = 1;
    assert(go(RC_WRITE, 1, 0, RESTORE_CHUNK, crc, &diff) == RS_ERASE);
    fail_erase = 0; fail_write = 1;
    assert(go(RC_WRITE, 1, 0, RESTORE_CHUNK, crc, &diff) == RS_PROGRAM);
    fail_write = 0; corrupt = 1;
    assert(go(RC_WRITE, 1, 0, RESTORE_CHUNK, crc, &diff) == RS_VERIFY);
    corrupt = 0;
    assert(go(RC_WRITE, 1, 0, RESTORE_CHUNK, crc, &diff) == RS_OK && !memcmp(F[1], buf, sizeof buf));

    /* A short last piece is fine; its CRC covers only its length. */
    uint32_t c4 = crc32_update(0, buf, 4096);
    assert(go(RC_WRITE, 1, RESTORE_EXT_SIZE - 4096, 4096, c4, &diff) == RS_OK);

    /* Arguments outside the flash, or not whole sectors, are refused before anything is read. */
    int e0 = erases;
    assert(go(RC_WRITE, 0, 0x1000 + 1, 4096, c4, &diff) == RS_ARGS);              /* not sector-aligned */
    assert(go(RC_WRITE, 0, 0, 4095, crc32_update(0, buf, 4095), &diff) == RS_ARGS);  /* not whole sectors */
    assert(go(RC_WRITE, 0, RESTORE_EXT_SIZE, 4096, c4, &diff) == RS_ARGS);          /* past the end */
    assert(go(RC_WRITE, 0, 0, 0, 0, &diff) == RS_ARGS);
    assert(go(RC_WRITE, 0, 0, RESTORE_CHUNK + 4096, 0, &diff) == RS_ARGS);
    assert(go(RC_WRITE, 3, 0, 4096, c4, &diff) == RS_ARGS);                        /* no such device */
    assert(go(9, 0, 0, 4096, c4, &diff) == RS_ARGS);                               /* no such command */
    assert(erases == e0);

    /* The internal flash: compared like the others, written only whole (by the caller, which restarts). */
    uint32_t c128 = crc32_update(0, buf, RESTORE_INT_SIZE);
    assert(go(RC_COMPARE, RD_INTERNAL, 0, RESTORE_INT_SIZE, c128, &diff) == RS_OK && diff > 0);
    assert(go(RC_WRITE, RD_INTERNAL, 0, RESTORE_INT_SIZE, c128, &diff) == RS_ARGS);  /* never piecemeal */
    assert(go(RC_INTERNAL, RD_INTERNAL, 0, RESTORE_INT_SIZE, c128, &diff) == RS_OK);
    assert(go(RC_INTERNAL, RD_INTERNAL, 0, 4096, c4, &diff) == RS_ARGS);             /* the whole of it only */
    assert(go(RC_INTERNAL, 0, 0, RESTORE_INT_SIZE, c128, &diff) == RS_ARGS);
    assert(go(RC_INTERNAL, RD_INTERNAL, 0, RESTORE_INT_SIZE, c128 ^ 1, &diff) == RS_CRC);
    assert(go(RC_COMPARE, RD_INTERNAL, 0x1F000, 0x2000, crc32_update(0, buf, 0x2000), &diff) == RS_ARGS);

    /* The network program's request path: /restore/<cmd>/<dev>/<addr hex>/<crc, 8 hex>. */
    uint32_t c, d, a, k;
    assert(restore_parse("/restore/2/1/40000/1a2b3c4d", &c, &d, &a, &k) && c == 2 && d == 1 && a == 0x40000 && k == 0x1a2b3c4du);
    assert(restore_parse("/restore/3/2/0/FFFFFFFF", &c, &d, &a, &k) && c == 3 && d == 2 && a == 0 && k == 0xFFFFFFFFu);
    static const char *bad[] = { "/restore/2/1/40000/1a2b3c4", "/restore/2/1/40000/1a2b3c4d0", "/restore/2/1//1a2b3c4d",
                                 "/restore/2/1/40000", "/restore/x/1/0/00000000", "/restore/2/1/123456789/00000000",
                                 "/restore/2/1/40000/1a2b3c4d/", "/restore/2/1/-4/00000000", "/restore/22/1/0/00000000",
                                 "/restore/2/1/0x40000/00000000", "/restore//1/0/00000000", "/install" };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) assert(!restore_parse(bad[i], &c, &d, &a, &k));

    printf("restore: ok\n");
    return 0;
}
