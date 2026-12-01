/* install.h: what the stub (or SWD) leaves for the install program. */
#ifndef INSTALL_H
#define INSTALL_H
#include <stdint.h>

#define INSTALL_MAILBOX   0x3001FF00u
#define INSTALL_MAGIC     0x4C54534Eu            /* "NSTL" */

typedef struct {
    uint32_t magic, dry_run;
    uint32_t app_addr, app_size, loader_addr, loader_size;
    volatile uint32_t step, error;               /* progress, for the status light and SWD */
} install_box_t;

enum { ST_START = 1, ST_CHECKED, ST_APP_WRITTEN, ST_APP_CONFIRMED, ST_FLASHING, ST_DRY_DONE };
enum { ER_NONE, ER_BOX, ER_BOARD, ER_APP, ER_LOADER, ER_FLASH_ID, ER_SLOT, ER_CONFIRM };

/* Pure: what to do, from what was found. Host-tested. */
int install_check(uint32_t phy_id, const char *app_why, const char *loader_why,
                  uint32_t flash0, uint32_t flash1);

/* Never returns. */
void install_run(void);
#endif
