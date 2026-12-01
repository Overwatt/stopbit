/* The switch's jack PHYs over MDIO (jacks.c), against a fake MDIO bus.
 *   cc -Isrc/net tests/test_jacks.c src/net/jacks.c */
#include "jacks.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint16_t R[32][32];             /* [address][register]; absent PHYs read 0xFFFF */
static bool rd(uint32_t a, uint32_t r, uint16_t *v) { *v = R[a][r]; return true; }

static void phy(int a, bool up, uint16_t lpa)
{
    R[a][0] = 0x1000;                  /* autonegotiation on */
    R[a][1] = up ? 0x7825 : 0x7809;    /* link (bit 2) and negotiation done (bit 5) when up */
    R[a][2] = 0x0022; R[a][3] = 0x1430;
    R[a][4] = 0x01E1; R[a][5] = lpa;
}

static int resets, reset_answers;      /* reset(): counts, and (if reset_answers) wakes the bus */
static void do_reset(void)
{
    resets++;
    if (reset_answers) { memset(R, 0xFF, sizeof R); R[1][2] = R[2][2] = 0x0022; R[1][3] = R[2][3] = 0x1430; }
}

int main(void)
{
    jack_t j[2];
    memset(R, 0xFF, sizeof R);
    assert(jacks_find(rd, j, 2) == 0);
    assert(jacks_poll(rd, j, 0));      /* nothing to ask: the network counts as up */

    phy(1, true, 0x01E1); phy(2, false, 0);
    assert(jacks_find(rd, j, 2) == 2 && j[0].addr == 1 && j[1].addr == 2 && j[0].id == 0x00221430u);
    assert(jacks_poll(rd, j, 2));
    assert(j[0].link && j[0].speed100 && j[0].full_duplex && !j[1].link);

    phy(1, false, 0); phy(2, true, 0x0061);    /* partner 10 Mb/s only, full and half */
    assert(jacks_poll(rd, j, 2));
    assert(!j[0].link && j[1].link && !j[1].speed100 && j[1].full_duplex);
    assert(!j[0].speed100 && !j[0].full_duplex);  /* a jack without link has no speed: not its last one */

    phy(2, false, 0);
    assert(!jacks_poll(rd, j, 2));

    phy(2, true, 0); R[2][0] = 0x2100;         /* autonegotiation off, forced 100 full */
    assert(jacks_poll(rd, j, 2) && j[1].speed100 && j[1].full_duplex);

    /* jacks_find_or_reset: reset only when nothing answers, then look again. */
    memset(R, 0xFF, sizeof R); resets = 0; reset_answers = 1;
    assert(jacks_find_or_reset(rd, j, 2, do_reset) == 2 && resets == 1 && j[0].addr == 1 && j[1].addr == 2);
    resets = 0;
    assert(jacks_find_or_reset(rd, j, 2, do_reset) == 2 && resets == 0);   /* answering now: no reset */
    memset(R, 0xFF, sizeof R);
    assert(jacks_find_or_reset(rd, j, 2, NULL) == 0);
    reset_answers = 0; resets = 0;
    assert(jacks_find_or_reset(rd, j, 2, do_reset) == 0 && resets == 1);   /* still silent: once */
    puts("ok");
    return 0;
}
