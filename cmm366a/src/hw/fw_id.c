/* fw_id.c — the app's identity block (fw_id.h), at 0x2A0 in each of its two links. */
#include "fw_id.h"
#include "version.h"

extern const uint32_t g_pfnVectors[];
extern uint32_t _image_end;

__attribute__((section(".fw_id"), used))
const fw_id_t g_fw_id = {FW_ID_MAGIC_APP, (uint32_t)g_pfnVectors, FW_VERSION, (uint32_t)&_image_end};
