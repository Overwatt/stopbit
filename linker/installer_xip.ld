/* The N580 installer stub: runs in place from QSPI flash, where the stock boot code maps the
 * payload (0x90001000 = start of the uploaded image). 4 KB; the table follows at 0x90002000. */
MEMORY
{
  QSPI (rx) : ORIGIN = 0x90001000, LENGTH = 0x1000
}
ENTRY(stub_reset)
SECTIONS
{
  .isr_vector : { KEEP(*(.isr_vector)) } > QSPI
  .text : { *(.text*) *(.rodata*) . = ALIGN(4); } > QSPI
  /* No RAM: static data must be const. */
  .data : { *(.data*) } > QSPI
  .bss  : { *(.bss*) *(COMMON) } > QSPI
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) }
}
ASSERT(SIZEOF(.data) == 0 && SIZEOF(.bss) == 0, "the stub has no writable static data")
