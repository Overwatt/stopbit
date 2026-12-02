/* The restore programs' hardware (restore.h), shared by the SWD one (restore.c) and the network one
 * (RESTORE_NET in http.c): the two chips, the internal flash read as memory, and the last step. */
#include <string.h>
#include "stm32h7xx_hal.h"
#include "system.h"
#include "slots.h"
#include "extflash.h"
#include "restore.h"

static void x_read(int dev, uint32_t addr, void *dst, uint32_t len)
{
    if (dev == RD_INTERNAL) { memcpy(dst, (const uint8_t *)FLASH_BANK1_BASE + addr, len); return; }
    extflash_read(dev, addr, dst, len);
}

const restore_ops_t restore_hw_ops = { x_read, extflash_erase, extflash_write };

void restore_internal(const uint8_t *img)
{
    /* Start the restored firmware as after a power cut: Stopbit's crash count and stay-in-loader
     * flag in the RTC backup registers mean nothing to it. */
    bkp_init();
    for (int i = 0; i < 32; i++) (&RTC->BKP0R)[i] = 0;
    self_flash(img, RESTORE_INT_SIZE);       /* writes, reads back, restarts */
}
