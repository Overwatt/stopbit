/*
 * jacks.h — The network jacks behind a switch (N580: KSZ8863), each a PHY on MDIO.
 * Pure: MDIO comes in as a function, so it runs on a computer too.
 */
#ifndef JACKS_H
#define JACKS_H
#include <stdbool.h>
#include <stdint.h>
typedef bool (*jacks_read_t)(uint32_t phy, uint32_t reg, uint16_t *val);
typedef struct { uint8_t addr, link, speed100, full_duplex; uint32_t id; } jack_t;
/* PHYs found, at most max, from address 1 up, then 0. */
int  jacks_find(jacks_read_t rd, jack_t *j, int max);
/* jacks_find; if none answered and reset is not NULL, reset() once and look again. Only when
 * nothing answers: a reset drops the link of whatever is chained through the second jack. */
int  jacks_find_or_reset(jacks_read_t rd, jack_t *j, int max, void (*reset)(void));
/* Re-reads each jack. Whether any has a link; true when there are none to ask. */
bool jacks_poll(jacks_read_t rd, jack_t *j, int n);
#endif
