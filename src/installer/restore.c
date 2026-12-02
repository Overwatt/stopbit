/* The SWD restore program's mailbox loop (restore.h); the hardware is in restore_hw.c. */
#include "stm32h7xx_hal.h"
#include "extflash.h"
#include "wdt.h"
#include "restore.h"

static void feed(void) { wdt_feed(); }

void restore_run(void)
{
    volatile restore_box_t *box = (volatile restore_box_t *)RESTORE_MAILBOX;
    extflash_meanwhile(feed);
    box->id0 = extflash_id(0);
    box->id1 = extflash_id(1);
    box->ready = RESTORE_MAGIC;
    for (;;) {
        wdt_feed();
        if (box->magic != RESTORE_MAGIC || box->seq == box->done) continue;
        uint32_t seq = box->seq, diff = 0;
        uint32_t r = restore_cmd(&restore_hw_ops, box->cmd, box->dev, box->addr, box->len, box->crc,
                                 (const uint8_t *)RESTORE_BUF, &diff);
        if (r == RS_OK && box->cmd == RC_INTERNAL) restore_internal((const uint8_t *)RESTORE_BUF);
        box->diff = diff;
        box->result = r;
        box->done = seq;
    }
}
