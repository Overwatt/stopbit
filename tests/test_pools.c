/* lwIP's pools (src/net/lwipopts.h, the firmware's) hold what it opens at most (bridge.h), on each board.
 *   cc -DAPP_IMAGE -Isrc/net -Isrc/app -Isrc/lib tests/test_pools.c        (and -DBOARD_N580 for the N580) */
#include "lwipopts.h"
#include "bridge.h"
#include <stdio.h>

int main(void)
{
    printf("%d ports: listeners %d of %d, connections %d of %d, UDP %d of %d\n", PORTS,
           NET_LISTENERS, MEMP_NUM_TCP_PCB_LISTEN, NET_TCP_PCBS, MEMP_NUM_TCP_PCB, NET_UDP_PCBS, MEMP_NUM_UDP_PCB);
    if (MEMP_NUM_TCP_PCB_LISTEN < NET_LISTENERS || MEMP_NUM_TCP_PCB < NET_TCP_PCBS || MEMP_NUM_UDP_PCB < NET_UDP_PCBS) {
        puts("FAIL: a pool is smaller than what the firmware opens");
        return 1;
    }
    puts("ok");
    return 0;
}
