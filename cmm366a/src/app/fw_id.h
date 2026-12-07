/* fw_id.h — the identity block at a fixed offset in every CMM366A image, the loader's and the
 * app's, as on Stopbit's images: tools/stopbitlib.py's image_identity reads magic, link_addr and
 * version. end is the address just past the image, so its size is end - link_addr. */
#ifndef FW_ID_H
#define FW_ID_H
#include <stdint.h>

#define FW_ID_OFFSET       0x2A0u
#define FW_ID_MAGIC_APP    0x50414D43u    /* "CMAP" */
#define FW_ID_MAGIC_LOADER 0x444C4D43u    /* "CMLD" */

typedef struct {
    uint32_t magic;
    uint32_t link_addr;
    char     version[24];
    uint32_t end;
} fw_id_t;                                /* 36 bytes, 0x2A0 to 0x2C4 */

extern const fw_id_t g_fw_id;             /* this image's (src/hw/fw_id.c; the loader's main.c) */
#endif
