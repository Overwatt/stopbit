#include "stm32h7xx_hal.h"
#include "board.h"
#include "board_init.h"

/* Put every GPIO the stock firmware drove at its stock idle level (the table is
 * the board file's). Which of the high ones (if any) is the PHY reset is not
 * known yet. */
void board_outputs_init(void)
{
    static const struct { GPIO_TypeDef *p; uint16_t hi, lo; } T[] = { BOARD_IDLE_OUTPUTS };
    GPIO_InitTypeDef g = { .Mode = GPIO_MODE_OUTPUT_PP, .Speed = GPIO_SPEED_FREQ_LOW };
    BOARD_IDLE_CLOCKS();
    for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) {
        T[i].p->BSRR = T[i].hi | ((uint32_t)T[i].lo << 16);
        g.Pin = T[i].hi | T[i].lo;
        HAL_GPIO_Init(T[i].p, &g);
    }
}
