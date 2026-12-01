/* plan.c: the install program's decision, apart from the hardware so it can be tested. */
#include "install.h"

#define PHY_ID_N580   0x00221430u   /* the KSZ8863's PHYs */
#define FLASH_ID_GD25Q16 0xC84015u

int install_check(uint32_t phy_id, const char *app_why, const char *loader_why,
                  uint32_t flash0, uint32_t flash1)
{
    if (phy_id != PHY_ID_N580) return ER_BOARD;
    if (app_why) return ER_APP;
    if (loader_why) return ER_LOADER;
    if (flash0 != FLASH_ID_GD25Q16 || flash1 != FLASH_ID_GD25Q16) return ER_FLASH_ID;
    return ER_NONE;
}
