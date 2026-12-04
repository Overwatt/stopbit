/* eeprom.c — see eeprom.h. Open-drain style: a line is released (input, the board's pull-up
 * takes it high) or driven low. Timing from TIM2 (board_us), not a loop count. */
#include "eeprom.h"
#include "board.h"
#include "stm32f2xx.h"

#define DEV 0x50u
#define SCL 8
#define SDA 9

/* Half a clock period: 5 to 6 us (TIM2 counts whole microseconds), so a little under 100 kHz. */
static void dly(void) {
    uint32_t t0 = board_us();
    while (board_us() - t0 < 6) {}
}

static void line(int pin, bool high) {
    if (high) GPIOB->MODER &= ~(3u << (2 * pin));                          /* input: released */
    else GPIOB->MODER = (GPIOB->MODER & ~(3u << (2 * pin))) | (1u << (2 * pin));   /* drive low */
}
static bool read_pin(int pin) { return (GPIOB->IDR >> pin) & 1u; }

static bool scl_high(void) {                     /* allows clock stretching, for about 2 ms */
    line(SCL, true);
    for (int i = 0; i < 400; i++) { if (read_pin(SCL)) return true; dly(); }
    return false;
}
static void start(void) { line(SDA, true); scl_high(); dly(); line(SDA, false); dly(); line(SCL, false); dly(); }
static void stop(void) { line(SDA, false); dly(); scl_high(); dly(); line(SDA, true); dly(); }

static bool put(uint8_t b) {                     /* true on ACK */
    for (int i = 7; i >= 0; i--) {
        line(SDA, (b >> i) & 1u); dly();
        scl_high(); dly(); line(SCL, false);
    }
    line(SDA, true); dly();
    scl_high(); dly();
    bool ack = !read_pin(SDA);
    line(SCL, false); dly();
    return ack;
}
static uint8_t get(bool ack) {
    uint8_t b = 0;
    line(SDA, true);
    for (int i = 0; i < 8; i++) {
        dly(); scl_high(); dly();
        b = (uint8_t)((b << 1) | read_pin(SDA));
        line(SCL, false);
    }
    line(SDA, !ack); dly();
    scl_high(); dly(); line(SCL, false);
    line(SDA, true);
    return b;
}

void eeprom_init(void) {
    GPIOB->BSRR = (1u << (SCL + 16)) | (1u << (SDA + 16));   /* when driven, drive low (atomic:
                                                                the RS485 IRQ also writes port B) */
    GPIOB->PUPDR &= ~((3u << (2 * SCL)) | (3u << (2 * SDA)));
    line(SCL, true);
    line(SDA, true);
    for (int i = 0; i < 9; i++) { line(SCL, false); dly(); scl_high(); dly(); }   /* free a stuck slave */
    stop();
}

static bool address(uint16_t addr) {
    return put(DEV << 1) && put((uint8_t)(addr >> 8)) && put((uint8_t)addr);
}

bool eeprom_read(uint16_t addr, uint8_t *d, size_t n) {
    if (addr + n > EEPROM_SIZE) return false;
    if (n == 0) return true;
    start();
    if (!address(addr)) { stop(); return false; }
    start();                                        /* repeated start, then read */
    if (!put((DEV << 1) | 1u)) { stop(); return false; }
    for (size_t i = 0; i < n; i++) {
        d[i] = get(i + 1 < n);
        if (i % 256 == 255) board_watchdog_feed();     /* 256 bytes take about 26 ms */
    }
    stop();
    return true;
}

/* The chip ACKs again once its write is done: tWR is 5 or 10 ms on 24C32s, 20 ms on some old
 * ones. Give up after 20 ms (each poll takes about 0.14 ms). */
static bool wait_ready(void) {
    uint32_t t0 = board_ms();
    do {
        start();
        bool ack = put(DEV << 1);
        stop();
        if (ack) return true;
    } while (board_ms() - t0 <= 20);
    return false;
}

bool eeprom_write(uint16_t addr, const uint8_t *d, size_t n) {
    if (addr + n > EEPROM_SIZE) return false;
    while (n) {
        size_t chunk = EEPROM_PAGE - (addr % EEPROM_PAGE);
        if (chunk > n) chunk = n;
        start();
        bool ok = address(addr);
        for (size_t i = 0; ok && i < chunk; i++) ok = put(d[i]);
        stop();
        if (!ok || !wait_ready()) return false;
        board_watchdog_feed();                      /* a page takes about 4 ms, plus tWR */
        addr = (uint16_t)(addr + chunk);
        d += chunk;
        n -= chunk;
    }
    return true;
}
