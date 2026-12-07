/* clock.h — the system clock: 120 MHz from the 8 MHz crystal, or from the internal RC if the
 * crystal doesn't start; and back to the reset state (the loader, before it starts the app).
 * The app and the loader share it. */
#ifndef CLOCK_H
#define CLOCK_H
#include <stdbool.h>
bool clock_init(void);        /* true: the crystal started */
void clock_reset(void);       /* the internal 16 MHz RC; PLL and crystal off; PLLCFGR at reset value; no wait states; caches reset */
#endif
