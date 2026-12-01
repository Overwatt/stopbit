#include <stdio.h>
#include <stdlib.h>
#include "install.h"

#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

int main(void)
{
    CHECK(install_check(0x00221430, NULL, NULL, 0xC84015, 0xC84015) == ER_NONE);
    CHECK(install_check(0x02430C54, NULL, NULL, 0xC84015, 0xC84015) == ER_BOARD);
    CHECK(install_check(0, NULL, NULL, 0xC84015, 0xC84015) == ER_BOARD);
    CHECK(install_check(0x00221430, "bad", NULL, 0xC84015, 0xC84015) == ER_APP);
    CHECK(install_check(0x00221430, NULL, "bad", 0xC84015, 0xC84015) == ER_LOADER);
    CHECK(install_check(0x00221430, "bad", "bad", 0xC84015, 0xC84015) == ER_APP);
    CHECK(install_check(0x00221430, NULL, NULL, 0, 0xC84015) == ER_FLASH_ID);
    CHECK(install_check(0x00221430, NULL, NULL, 0xC84015, 0xFFFFFF) == ER_FLASH_ID);
    CHECK(install_check(0x02430C54, "bad", "bad", 0, 0) == ER_BOARD);
    CHECK(install_check(0x00221430, NULL, "bad", 0, 0) == ER_LOADER);
    printf("install_plan: all checks pass\n");
    return 0;
}
