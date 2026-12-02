/* The network restore program (RESTORE_NET): the loader's code, sent to a running loader with
 * POST /run, which puts it at STAGE_ADDR and starts it. The pieces it is sent go above it, at
 * RESTORE_NET_BUF (0x24040000, 256 KB): the image must stay under that. */
MEMORY
{
  AXI     (xrw) : ORIGIN = 0x24000000, LENGTH = 256K
  ITCMRAM (xrw) : ORIGIN = 0x00000400, LENGTH = 63K   /* skip NULL */
  DTCMRAM (xrw) : ORIGIN = 0x20000000, LENGTH = 128K
  RAM_D2  (xrw) : ORIGIN = 0x30000000, LENGTH = 288K
}
REGION_ALIAS("CODE", AXI);
/* Uncached, for Ethernet DMA (eth_mac.c). */
DMA_D2_SIZE = 32K;
INCLUDE sections.ld
