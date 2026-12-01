#include "jacks.h"
#ifndef BOARD_ETH_SWITCH
#include "board.h"                      /* the firmware: the board file says */
#endif
#ifdef BOARD_ETH_SWITCH

int jacks_find(jacks_read_t rd, jack_t *j, int max)
{
    int n = 0;
    for (uint32_t k = 1; k <= 32 && n < max; k++) {
        uint32_t a = k & 31u;
        uint16_t id1, id2;
        if (!rd(a, 2, &id1) || !rd(a, 3, &id2)) break;
        if (id1 == 0xFFFF || (id1 == 0 && id2 == 0)) continue;
        j[n] = (jack_t){ .addr = (uint8_t)a, .id = (uint32_t)id1 << 16 | id2 };
        n++;
    }
    return n;
}

int jacks_find_or_reset(jacks_read_t rd, jack_t *j, int max, void (*reset)(void))
{
    int n = jacks_find(rd, j, max);
    if (n == 0 && reset) {
        reset();
        n = jacks_find(rd, j, max);
    }
    return n;
}

bool jacks_poll(jacks_read_t rd, jack_t *j, int n)
{
    bool any = n == 0;
    for (int i = 0; i < n; i++) {
        uint16_t bmcr, bmsr, anar, lpa;
        /* BMSR's link bit latches low: the second read is the state now. */
        if (!rd(j[i].addr, 1, &bmsr) || !rd(j[i].addr, 1, &bmsr) || !rd(j[i].addr, 0, &bmcr)) continue;
        j[i].link = (bmsr & (1u << 2)) != 0;
        if (!j[i].link) { j[i].speed100 = j[i].full_duplex = false; continue; }     /* not the last link's */
        any = true;
        if (!(bmcr & (1u << 12))) {                     /* forced */
            j[i].speed100 = (bmcr & (1u << 13)) != 0;
            j[i].full_duplex = (bmcr & (1u << 8)) != 0;
        } else if (rd(j[i].addr, 4, &anar) && rd(j[i].addr, 5, &lpa)) {
            uint16_t c = anar & lpa;
            j[i].speed100 = (c & 0x0180) != 0;
            j[i].full_duplex = j[i].speed100 ? (c & 0x0100) != 0 : (c & 0x0040) != 0;
        }
    }
    return any;
}
#endif
