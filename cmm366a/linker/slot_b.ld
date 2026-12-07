/* slot_b.ld — the app linked for slot B (sectors 6 and 7: 256 KB). Held to 208 KB, as every
 * image must also fit slot A. */
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08040000, LENGTH = 208K
  RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 128K
}
INCLUDE sections.ld
