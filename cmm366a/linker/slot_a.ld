/* slot_a.ld — the app linked for slot A (sectors 3 to 5). */
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x0800C000, LENGTH = 208K
  RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 128K
}
INCLUDE sections.ld
