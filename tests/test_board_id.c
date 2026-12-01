/* The identity each board's images carry: magic numbers and names (fw_id.h). */
#include "fw_id.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    uint32_t app = FW_ID_MAGIC_APP, ld = FW_ID_MAGIC_LOADER;
#ifdef BOARD_N580
    assert(!memcmp(&app, "N8AP", 4) && !memcmp(&ld, "N8LD", 4));
    assert(!strcmp(BOARD_ID, "n580") && !strcmp(BOARD_MODEL, "N580") && !strcmp(BOARD_HOST_PREFIX, "n580"));
#else
    assert(!memcmp(&app, "N5AP", 4) && !memcmp(&ld, "N5LD", 4));
    assert(!strcmp(BOARD_ID, "n540") && !strcmp(BOARD_MODEL, "N540") && !strcmp(BOARD_HOST_PREFIX, "n540"));
#endif
    puts("ok");
    return 0;
}
