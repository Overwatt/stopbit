/*
 * The install program: runs from RAM, started by the stub that the stock web page
 * loaded. Checks the board, writes the app into a slot (confirmed), then writes the
 * loader into internal flash with self_flash(), which restarts.
 * Nothing before step 4 writes any flash; with dry_run set nothing is written at all.
 */
#include "stm32h7xx_hal.h"
#include "board.h"
#include "system.h"
#include "slots.h"
#include "extflash.h"
#include "eth_mac.h"
#include "wdt.h"
#include "install.h"
#include "led.h"

static void led_init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    GPIO_InitTypeDef g = { .Pin = BOARD_LED_PIN, .Mode = GPIO_MODE_OUTPUT_PP,
                           .Pull = GPIO_NOPULL, .Speed = GPIO_SPEED_FREQ_LOW };
    HAL_GPIO_Init(BOARD_LED_PORT, &g);
}

static void led(int on)
{
    BOARD_LED_PORT->BSRR = led_bsrr(BOARD_LED_PIN, on, BOARD_LED_ACTIVE_LOW);
}

static void delay_feed(uint32_t ms)
{
    while (ms) { uint32_t n = ms > 10 ? 10 : ms; HAL_Delay(n); wdt_feed(); ms -= n; }
}

/* Stop: `error` short blinks, a 1.5 s pause, again (the pause is the same for every error, so the
 * groups can be counted); no error (a finished dry run): steady 1 Hz. */
static void stop(volatile install_box_t *box, uint32_t err)
{
    box->error = err;
    led_init();
    for (;;) {
        if (err == ER_NONE) {
            led(1); delay_feed(500); led(0); delay_feed(500);
        } else {
            for (uint32_t i = 0; i < err; i++) {
                led(1); delay_feed(150); led(0); delay_feed(150);
            }
            delay_feed(1500);
        }
    }
}

void install_run(void)
{
    volatile install_box_t *box = (volatile install_box_t *)INSTALL_MAILBOX;

    box->step = ST_START;
    if (box->magic != INSTALL_MAGIC) stop(box, ER_BOX);

    const uint8_t *app    = (const uint8_t *)box->app_addr;
    const uint8_t *loader = (const uint8_t *)box->loader_addr;
    uint32_t app_size = box->app_size, loader_size = box->loader_size;
    uint32_t dry = box->dry_run;

    static const uint8_t mac[6] = { 0x02, 0, 0, 0, 0, 1 };   /* any: only the MDIO is used */
    eth_init(mac);
    wdt_feed();
    extflash_init();

    int err = install_check(g_eth.phy_id, image_check_app(app, app_size),
                            image_check_loader(loader, loader_size),
                            extflash_id(0), extflash_id(1));
    if (err != ER_NONE) stop(box, (uint32_t)err);
    box->step = ST_CHECKED;
    if (dry) { box->step = ST_DRY_DONE; stop(box, ER_NONE); }

    int s = SLOT_NONE;
    if (slots_install(app, app_size, SLOT_NONE, &s)) stop(box, ER_SLOT);
    box->step = ST_APP_WRITTEN;
    if (!slots_confirm(s)) stop(box, ER_CONFIRM);
    box->step = ST_APP_CONFIRMED;

    box->step = ST_FLASHING;
    /* Stock's RTC backup registers survive the restart: a stale crash count or stay-in-loader flag
     * there could keep the new loader in network mode instead of starting the app. */
    bkp_init();
    bkp_set(BKP_CRASHES, 0);
    bkp_set(BKP_STAY, 0);
    self_flash(loader, loader_size);
    for (;;) wdt_feed();      /* not reached */
}
