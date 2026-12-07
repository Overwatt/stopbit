/* loader.ld — the CMM366A loader: sector 0, at most 16 KB (a bigger one fails to link). */
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 16K
  RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 128K
}
INCLUDE sections.ld
