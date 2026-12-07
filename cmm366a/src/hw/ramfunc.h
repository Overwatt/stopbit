/* ramfunc.h — RAMFUNC: code that runs from RAM (copied with .data; linker/sections.ld). Every
 * read of flash waits while flash is erased or programmed, so the flash writer and the
 * interrupt handlers that must run meanwhile (SysTick, the UARTs) are here. Code marked so
 * must call nothing outside it and read no constant in flash: tools/check_ramfunc.py checks
 * after every link. */
#ifndef RAMFUNC_H
#define RAMFUNC_H
#define RAMFUNC __attribute__((section(".ramfunc"), noinline, long_call))
#endif
