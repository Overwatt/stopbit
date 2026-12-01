/* fw_id.h — Identity block at a fixed offset in every image we build. */
#ifndef FW_ID_H
#define FW_ID_H
#include <stdint.h>
#define FW_ID_OFFSET        0x2A0u          /* just past the vector table */
/* The board an image is for (BOARD_N580 comes from the build): each board's loader and
 * install page refuse the other's images by their magic numbers. */
#ifdef BOARD_N580
#define FW_ID_MAGIC_LOADER  0x444C384Eu     /* "N8LD" */
#define FW_ID_MAGIC_APP     0x5041384Eu     /* "N8AP" */
#define BOARD_ID            "n580"
#define BOARD_MODEL         "N580"
#define BOARD_HOST_PREFIX   "n580"
#else
#define FW_ID_MAGIC_LOADER  0x444C354Eu     /* "N5LD" */
#define FW_ID_MAGIC_APP     0x5041354Eu     /* "N5AP" */
#define BOARD_ID            "n540"
#define BOARD_MODEL         "N540"
#define BOARD_HOST_PREFIX   "n540"
#endif
typedef struct {
    uint32_t magic;
    uint32_t link_addr;
    char     version[24];
} fw_id_t;
extern const fw_id_t g_fw_id;
#endif
