/* CMM366A bring-up console.
 *
 * A USB serial console (CDC ACM) for mapping the board from a computer:
 *   pins        which pins another chip drives (internal pull-up vs pull-down test)
 *   watch       report pin changes live (button, digital inputs)
 *   blink/out   drive one pin, to find LEDs and the relay
 *   scan/at     look for the WiFi module's AT firmware on each USART, talk to it
 *   bridge      pass bytes between USB and a USART
 *   dfu         restart into the ST ROM bootloader (USB DFU) for the next flash
 *
 * Bare-metal, register level. The crystal is 8 MHz (HLC 8.000): 120 MHz core, 48 MHz USB.
 * Never touched: PA11/PA12 (USB), PA13/PA14 (SWD), PH0/PH1 (HSE), PC14/PC15 (LSE).
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "stm32f2xx.h"
#include "tusb.h"

/* ---------------------------------------------------------------- time --- */

static volatile uint32_t ms_ticks;
void SysTick_Handler(void) { ms_ticks++; }
uint32_t tusb_time_millis_api(void) { return ms_ticks; }

/* ---------------------------------------------------------------- clock --- */

static int hse_ok;
static uint32_t pclk1 = 16000000, pclk2 = 16000000;

static void clock_init(void) {
    /* Start from HSI whatever ran before (the ROM bootloader may have left the PLL on). */
    RCC->CR |= RCC_CR_HSION;
    while (!(RCC->CR & RCC_CR_HSIRDY)) {}
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_HSI;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) {}
    RCC->CR &= ~RCC_CR_PLLON;
    while (RCC->CR & RCC_CR_PLLRDY) {}

    RCC->CR |= RCC_CR_HSEON;
    for (uint32_t i = 0; i < 1000000; i++) {
        if (RCC->CR & RCC_CR_HSERDY) { hse_ok = 1; break; }
    }

    /* 3 wait states for 120 MHz at 3.3 V; AHB /1, APB1 /4 (30 MHz), APB2 /2 (60 MHz). */
    FLASH->ACR = FLASH_ACR_PRFTEN | FLASH_ACR_ICEN | FLASH_ACR_DCEN | FLASH_ACR_LATENCY_3WS;
    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2))
              | RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE1_DIV4 | RCC_CFGR_PPRE2_DIV2;

    /* VCO in = 1 MHz, VCO = 240 MHz, SYSCLK = 240/2 = 120 MHz, USB = 240/5 = 48 MHz. */
    uint32_t m = hse_ok ? 8 : 16;
    RCC->PLLCFGR = (m << RCC_PLLCFGR_PLLM_Pos) | (240u << RCC_PLLCFGR_PLLN_Pos)
                 | (0u << RCC_PLLCFGR_PLLP_Pos) | (5u << RCC_PLLCFGR_PLLQ_Pos)
                 | (hse_ok ? RCC_PLLCFGR_PLLSRC_HSE : RCC_PLLCFGR_PLLSRC_HSI);
    RCC->CR |= RCC_CR_PLLON;
    while (!(RCC->CR & RCC_CR_PLLRDY)) {}
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) {}

    SystemCoreClock = 120000000;
    pclk1 = 30000000;
    pclk2 = 60000000;
}

/* ------------------------------------------------- ROM bootloader (DFU) --- */

#define BOOT_MAGIC 0xB007D0F0u
static uint32_t boot_request __attribute__((section(".noinit")));

static void jump_to_rom_bootloader(void) {
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    SYSCFG->MEMRMP = 1;                       /* system memory at 0x00000000 */
    SCB->VTOR = 0x1FFF0000;
    uint32_t sp = *(volatile uint32_t *)0x1FFF0000;
    uint32_t pc = *(volatile uint32_t *)0x1FFF0004;
    __set_MSP(sp);
    ((void (*)(void))pc)();
    for (;;) {}
}

/* ---------------------------------------------------------------- GPIO --- */

static GPIO_TypeDef *const ports[] = {GPIOA, GPIOB, GPIOC, GPIOD};

typedef struct { uint8_t port, pin; } pin_t;

static int pin_driven_by_us(int port, int pin);

static int pin_reserved(int port, int pin) {
    if (port == 0 && (pin == 11 || pin == 12 || pin == 13 || pin == 14)) return 1; /* USB, SWD */
    if (port == 2 && (pin == 14 || pin == 15)) return 1;                           /* LSE */
    if (port == 3 && pin != 2) return 1;                       /* LQFP64 has only PD2 */
    return 0;
}

static void gpio_af(int port, int pin, uint32_t af);
static void gpio_pull(int port, int pin, uint32_t pull);
static void gpio_mode(int port, int pin, uint32_t mode);

static int parse_pin(const char *s, pin_t *p) {
    if (!s || (s[0] != 'P' && s[0] != 'p')) return 0;
    char c = (char)(s[1] | 0x20);
    if (c < 'a' || c > 'd') return 0;
    char *end;
    long n = strtol(s + 2, &end, 10);
    if (end == s + 2 || *end || n < 0 || n > 15) return 0;
    p->port = (uint8_t)(c - 'a');
    p->pin = (uint8_t)n;
    if (p->port == 0 && (p->pin == 11 || p->pin == 12)) return 0;   /* USB: never */
    if (p->port == 3 && p->pin != 2) return 0;                       /* not on LQFP64 */
    return 1;   /* SWD (PA13/PA14) and LSE (PC14/PC15) allowed for out/blink only */
}

static void gpio_mode(int port, int pin, uint32_t mode) {   /* 0 in, 1 out, 2 AF, 3 analog */
    GPIO_TypeDef *g = ports[port];
    g->MODER = (g->MODER & ~(3u << (2 * pin))) | (mode << (2 * pin));
}
static void gpio_pull(int port, int pin, uint32_t pull) {   /* 0 none, 1 up, 2 down */
    GPIO_TypeDef *g = ports[port];
    g->PUPDR = (g->PUPDR & ~(3u << (2 * pin))) | (pull << (2 * pin));
}
static void gpio_af(int port, int pin, uint32_t af) {
    GPIO_TypeDef *g = ports[port];
    g->AFR[pin >> 3] = (g->AFR[pin >> 3] & ~(0xFu << (4 * (pin & 7)))) | (af << (4 * (pin & 7)));
}
static void gpio_speed(int port, int pin, uint32_t sp) {
    GPIO_TypeDef *g = ports[port];
    g->OSPEEDR = (g->OSPEEDR & ~(3u << (2 * pin))) | (sp << (2 * pin));
}
static int pin_driven_by_us(int port, int pin) {   /* an output we set with out/blink */
    return ((ports[port]->MODER >> (2 * pin)) & 3u) == 1u;
}
static int gpio_read(int port, int pin) { return (int)((ports[port]->IDR >> pin) & 1u); }
static void gpio_write(int port, int pin, int v) {
    ports[port]->BSRR = v ? (1u << pin) : (1u << (pin + 16));
}
static void gpio_release(int port, int pin) {   /* back to the reset state */
    if (port == 0 && (pin == 13 || pin == 14)) {  /* SWDIO / SWCLK: AF0, pull-up / pull-down */
        gpio_af(port, pin, 0);
        gpio_pull(port, pin, pin == 13 ? 1 : 2);
        gpio_mode(port, pin, 2);
        return;
    }
    gpio_mode(port, pin, 0);
    gpio_pull(port, pin, 0);
}

/* ------------------------------------------------------------- console --- */

static void service(void);

static void con_write(const char *s, size_t n) {
    uint32_t t0 = ms_ticks;
    while (n) {
        if (!tud_mounted()) return;
        uint32_t room = tud_cdc_write_available();
        if (room == 0) {
            tud_cdc_write_flush();
            service();
            if (ms_ticks - t0 > 500) return;   /* nobody reading: drop */
            continue;
        }
        uint32_t k = n < room ? (uint32_t)n : room;
        tud_cdc_write(s, k);
        s += k;
        n -= k;
    }
    tud_cdc_write_flush();
}

static void con_printf(const char *fmt, ...) {
    char buf[320];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof buf) n = sizeof buf - 1;
    con_write(buf, (size_t)n);
}

/* Show bytes from another device readably: \r \n \xNN. */
static void con_escaped(const uint8_t *d, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t c = d[i];
        if (c == '\r') con_printf("\\r");
        else if (c == '\n') con_printf("\\n");
        else if (c >= 0x20 && c < 0x7F && c != '\\') con_printf("%c", c);
        else con_printf("\\x%02x", c);
    }
}

static int key_pressed(void) {
    if (tud_cdc_available()) {
        uint8_t c;
        tud_cdc_read(&c, 1);
        return 1;
    }
    return 0;
}

static void service(void) { tud_task(); }

static void wait_ms(uint32_t ms) {
    uint32_t t0 = ms_ticks;
    while (ms_ticks - t0 < ms) service();
}

/* ---------------------------------------------------------------- UARTs --- */

typedef struct {
    const char *name;
    USART_TypeDef *u;
    uint8_t apb2;          /* 1: APB2 (60 MHz), 0: APB1 (30 MHz) */
    uint32_t enbit;
    IRQn_Type irq;
    uint8_t txport, txpin, rxport, rxpin, af;
} uart_opt_t;

/* The STM32F205 LQFP64 USART pin options. */
static const uart_opt_t uarts[] = {
    {"usart1",  USART1, 1, RCC_APB2ENR_USART1EN, USART1_IRQn, 0, 9,  0, 10, 7},
    {"usart1b", USART1, 1, RCC_APB2ENR_USART1EN, USART1_IRQn, 1, 6,  1, 7,  7},
    {"usart2",  USART2, 0, RCC_APB1ENR_USART2EN, USART2_IRQn, 0, 2,  0, 3,  7},
    {"usart3",  USART3, 0, RCC_APB1ENR_USART3EN, USART3_IRQn, 1, 10, 1, 11, 7},
    {"usart3c", USART3, 0, RCC_APB1ENR_USART3EN, USART3_IRQn, 2, 10, 2, 11, 7},
    {"uart4",   UART4,  0, RCC_APB1ENR_UART4EN,  UART4_IRQn,  0, 0,  0, 1,  8},
    {"uart4c",  UART4,  0, RCC_APB1ENR_UART4EN,  UART4_IRQn,  2, 10, 2, 11, 8},
    {"uart5",   UART5,  0, RCC_APB1ENR_UART5EN,  UART5_IRQn,  2, 12, 3, 2,  8},
    {"usart6",  USART6, 1, RCC_APB2ENR_USART6EN, USART6_IRQn, 2, 6,  2, 7,  8},
};
#define NUARTS (sizeof uarts / sizeof uarts[0])

static const uart_opt_t *ucur;
static uint32_t ubaud;
static volatile uint8_t urx[4096];
static volatile uint16_t urx_head, urx_tail;
static volatile uint32_t urx_dropped;

static void uart_irq(USART_TypeDef *u) {
    uint32_t sr = u->SR;
    if (sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        uint8_t c = (uint8_t)u->DR;   /* reading DR after SR clears the error flags too */
        if (ucur && ucur->u == u && (sr & USART_SR_RXNE)) {
            uint16_t next = (uint16_t)((urx_head + 1) % sizeof urx);
            if (next != urx_tail) { urx[urx_head] = c; urx_head = next; }
            else urx_dropped++;
        }
    }
}
void USART1_IRQHandler(void) { uart_irq(USART1); }
void USART2_IRQHandler(void) { uart_irq(USART2); }
void USART3_IRQHandler(void) { uart_irq(USART3); }
void UART4_IRQHandler(void)  { uart_irq(UART4); }
void UART5_IRQHandler(void)  { uart_irq(UART5); }
void USART6_IRQHandler(void) { uart_irq(USART6); }

static size_t uart_take(uint8_t *d, size_t max) {
    size_t n = 0;
    while (n < max && urx_tail != urx_head) {
        d[n++] = urx[urx_tail];
        urx_tail = (uint16_t)((urx_tail + 1) % sizeof urx);
    }
    return n;
}

static void uart_close(void) {
    if (!ucur) return;
    NVIC_DisableIRQ(ucur->irq);
    ucur->u->CR1 = 0;
    gpio_release(ucur->txport, ucur->txpin);
    gpio_release(ucur->rxport, ucur->rxpin);
    ucur = NULL;
}

static void uart_open(const uart_opt_t *o, uint32_t baud) {
    if (ucur == o && ubaud == baud) return;
    uart_close();
    if (o->apb2) RCC->APB2ENR |= o->enbit; else RCC->APB1ENR |= o->enbit;
    (void)RCC->APB1ENR;
    USART_TypeDef *u = o->u;
    u->CR1 = 0;
    u->CR2 = 0;
    u->CR3 = 0;
    uint32_t pclk = o->apb2 ? pclk2 : pclk1;
    u->BRR = (pclk + baud / 2) / baud;   /* oversampling 16: BRR = USARTDIV in 12.4 */
    gpio_af(o->txport, o->txpin, o->af);
    gpio_af(o->rxport, o->rxpin, o->af);
    gpio_speed(o->txport, o->txpin, 1);
    gpio_pull(o->rxport, o->rxpin, 1);   /* idle high if nothing drives it */
    gpio_mode(o->txport, o->txpin, 2);
    gpio_mode(o->rxport, o->rxpin, 2);
    urx_head = urx_tail = 0;
    urx_dropped = 0;
    ucur = o;
    ubaud = baud;
    u->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
    NVIC_SetPriority(o->irq, 1);
    NVIC_EnableIRQ(o->irq);
}

static void uart_write(const uint8_t *d, size_t n) {
    if (!ucur) return;
    for (size_t i = 0; i < n; i++) {
        while (!(ucur->u->SR & USART_SR_TXE)) {}
        ucur->u->DR = d[i];
    }
    while (!(ucur->u->SR & USART_SR_TC)) {}
}

static const uart_opt_t *find_uart(const char *name) {
    for (size_t i = 0; i < NUARTS; i++)
        if (name && strcmp(name, uarts[i].name) == 0) return &uarts[i];
    return NULL;
}

static const char port_letter[] = "ABCD";

static int contains(const uint8_t *d, size_t n, const char *needle) {
    size_t k = strlen(needle);
    for (size_t i = 0; i + k <= n; i++)
        if (memcmp(d + i, needle, k) == 0) return 1;
    return 0;
}

/* ------------------------------------------------------------ commands --- */

static void cmd_help(void) {
    con_printf(
        "info                    clocks, chip, flash size, uptime\r\n"
        "pins                    pull-up/pull-down test of every free pin\r\n"
        "watch [up|down] [s]     report pin changes (default up, 30 s; any key stops)\r\n"
        "blink <pin> [s]         toggle a pin at 2 Hz (default 5 s), then release it\r\n"
        "                        (out/blink may use PA13/PA14 and PC14/PC15: SWD stops while driven)\r\n"
        "out <pin> <0|1|z>       drive a pin low/high, or release it\r\n"
        "uarts                   list USART pin options\r\n"
        "scan [baud]             send AT on every USART option and baud, report replies\r\n"
        "at <uart> <baud> <cmd>  send one AT command, show the reply (uart stays open)\r\n"
        "bridge <uart> <baud>    pass bytes USB <-> USART until Ctrl-]\r\n"
        "close                   close the open USART, release its pins\r\n"
        "loop [uart|all] [baud]  send a marker, show what comes back (loopback wire)\r\n"
        "tx <uart> <baud> <ms> <text> [pin 0|1]  repeat a line, holding a pin only while sending\r\n"
        "mb <unit> <fc> <addr> <n> [baud]  one Modbus RTU read (FC 1-4) on the RS485 port\r\n"
        "i2cscan [scl] [sda]     I2C address scan, bit-banged (default PB8 PB9)\r\n"
        "spiid <cs>              read a SPI flash JEDEC ID on PA5/PA6/PA7\r\n"
        "eedump [n] [addr]       read-only dump of the I2C EEPROM (default 256 bytes, 0x50)\r\n"
        "dfu                     restart into the ST ROM bootloader (USB DFU)\r\n"
        "reset                   restart\r\n");
}

static void cmd_info(void) {
    con_printf("clock: %s, core %lu MHz, APB1 %lu MHz, APB2 %lu MHz\r\n",
               hse_ok ? "HSE 8 MHz" : "HSE FAILED, on HSI 16 MHz",
               SystemCoreClock / 1000000, pclk1 / 1000000, pclk2 / 1000000);
    uint32_t id = DBGMCU->IDCODE;
    con_printf("chip: DEV_ID 0x%03lx REV_ID 0x%04lx, flash %u KB\r\n",
               id & 0xFFF, id >> 16, *(volatile uint16_t *)0x1FFF7A22);
    con_printf("uptime: %lu ms\r\n", ms_ticks);
    if (ucur) con_printf("open uart: %s at %lu\r\n", ucur->name, ubaud);
}

/* Classify a pin: 'o' open (follows our pulls), 'H' held high, 'L' held low, '?' odd. */
static char pin_class(int port, int pin) {
    gpio_mode(port, pin, 0);
    gpio_pull(port, pin, 1);
    wait_ms(2);
    int up = gpio_read(port, pin);
    gpio_pull(port, pin, 2);
    wait_ms(2);
    int down = gpio_read(port, pin);
    gpio_pull(port, pin, 0);
    if (up && !down) return 'o';
    if (up && down) return 'H';
    if (!up && !down) return 'L';
    return '?';
}

static void cmd_pins(void) {
    uart_close();
    static const char *const label[] = {"held high", "held low", "open (nothing drives it)", "odd"};
    static const char cls[] = "HLo?";
    char found[4][200];
    size_t len[4] = {0};
    for (int k = 0; k < 4; k++) found[k][0] = 0;
    char ours[120];
    size_t olen = 0;
    ours[0] = 0;
    for (int port = 0; port < 4; port++) {
        for (int pin = 0; pin < 16; pin++) {
            if (pin_reserved(port, pin)) continue;
            if (pin_driven_by_us(port, pin)) {
                olen += (size_t)snprintf(ours + olen, sizeof ours - olen, " P%c%d=%d", port_letter[port], pin,
                                         (int)((ports[port]->ODR >> pin) & 1u));
                continue;
            }
            char c = pin_class(port, pin);
            int k = (int)(strchr(cls, c) - cls);
            len[k] += (size_t)snprintf(found[k] + len[k], sizeof found[k] - len[k], " P%c%d",
                                       port_letter[port], pin);
        }
    }
    for (int k = 0; k < 4; k++)
        if (len[k]) con_printf("%s:%s\r\n", label[k], found[k]);
    if (olen) con_printf("driven by us (not tested):%s\r\n", ours);
}

static void cmd_watch(int argc, char **argv) {
    uart_close();
    int up = 1;
    uint32_t secs = 30;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "down") == 0) up = 0;
        else if (strcmp(argv[i], "up") == 0) up = 1;
        else secs = (uint32_t)strtoul(argv[i], NULL, 10);
    }
    /* Open pins get the chosen pull so they don't float; driven pins keep no pull. */
    for (int port = 0; port < 4; port++)
        for (int pin = 0; pin < 16; pin++)
            if (!pin_reserved(port, pin) && !pin_driven_by_us(port, pin) && pin_class(port, pin) == 'o')
                gpio_pull(port, pin, up ? 1 : 2);
    wait_ms(5);
    uint32_t last[4];
    for (int port = 0; port < 4; port++) last[port] = ports[port]->IDR;
    con_printf("watching %lu s, open pins pulled %s; any key stops\r\n", secs, up ? "up" : "down");
    uint32_t t0 = ms_ticks;
    while (ms_ticks - t0 < secs * 1000) {
        service();
        if (key_pressed()) break;
        for (int port = 0; port < 4; port++) {
            uint32_t now = ports[port]->IDR, diff = now ^ last[port];
            for (int pin = 0; pin < 16; pin++) {
                if (!(diff & (1u << pin)) || pin_reserved(port, pin)) continue;
                con_printf("%6lu ms  P%c%d %d -> %d\r\n", ms_ticks - t0, port_letter[port], pin,
                           (int)((last[port] >> pin) & 1), (int)((now >> pin) & 1));
            }
            last[port] = now;
        }
    }
    for (int port = 0; port < 4; port++)
        for (int pin = 0; pin < 16; pin++)
            if (!pin_reserved(port, pin) && !pin_driven_by_us(port, pin)) gpio_pull(port, pin, 0);
    con_printf("done\r\n");
}

static void cmd_blink(int argc, char **argv) {
    pin_t p;
    if (argc < 2 || !parse_pin(argv[1], &p)) { con_printf("usage: blink <pin> [s]\r\n"); return; }
    uint32_t secs = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 10) : 5;
    gpio_write(p.port, p.pin, 0);
    gpio_mode(p.port, p.pin, 1);
    con_printf("blinking P%c%d for %lu s; any key stops\r\n", port_letter[p.port], p.pin, secs);
    uint32_t t0 = ms_ticks;
    int v = 0;
    while (ms_ticks - t0 < secs * 1000) {
        v = !v;
        gpio_write(p.port, p.pin, v);
        uint32_t t1 = ms_ticks;
        while (ms_ticks - t1 < 250) service();
        if (key_pressed()) break;
    }
    gpio_release(p.port, p.pin);
    con_printf("released\r\n");
}

static void cmd_out(int argc, char **argv) {
    pin_t p;
    if (argc < 3 || !parse_pin(argv[1], &p)) { con_printf("usage: out <pin> <0|1|z>\r\n"); return; }
    if (argv[2][0] == 'z') { gpio_release(p.port, p.pin); con_printf("released\r\n"); return; }
    gpio_write(p.port, p.pin, argv[2][0] == '1');
    gpio_mode(p.port, p.pin, 1);
    con_printf("P%c%d = %c\r\n", port_letter[p.port], p.pin, argv[2][0] == '1' ? '1' : '0');
}

static void cmd_uarts(void) {
    for (size_t i = 0; i < NUARTS; i++)
        con_printf("%-8s TX P%c%d  RX P%c%d\r\n", uarts[i].name, port_letter[uarts[i].txport],
                   uarts[i].txpin, port_letter[uarts[i].rxport], uarts[i].rxpin);
}

static void cmd_scan(int argc, char **argv) {
    static const uint32_t bauds[] = {115200, 9600, 57600, 38400, 19200, 230400, 460800, 921600};
    uint32_t only = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 0;
    int hits = 0;
    for (size_t i = 0; i < NUARTS; i++) {
        for (size_t b = 0; b < sizeof bauds / sizeof bauds[0]; b++) {
            if (only && bauds[b] != only) continue;
            uart_open(&uarts[i], bauds[b]);
            wait_ms(5);
            uint8_t junk[64];
            while (uart_take(junk, sizeof junk)) {}
            uart_write((const uint8_t *)"AT\r", 3);
            wait_ms(150);
            uint8_t got[96];
            size_t n = uart_take(got, sizeof got);
            if (n) {
                int ok = 0;
                for (size_t k = 0; k + 1 < n; k++)
                    if (got[k] == 'O' && got[k + 1] == 'K') ok = 1;
                con_printf("%s %-8s %6lu: %u bytes: ", ok ? "OK " : "   ", uarts[i].name, bauds[b],
                           (unsigned)n);
                con_escaped(got, n);
                con_printf("\r\n");
                hits++;
            }
            uart_close();
            if (key_pressed()) { con_printf("stopped\r\n"); return; }
        }
    }
    con_printf("scan done, %d replies\r\n", hits);
}

static void cmd_at(int argc, char **argv) {
    if (argc < 4) { con_printf("usage: at <uart> <baud> <command...>\r\n"); return; }
    const uart_opt_t *o = find_uart(argv[1]);
    uint32_t baud = (uint32_t)strtoul(argv[2], NULL, 10);
    if (!o || !baud) { con_printf("unknown uart or baud (see: uarts)\r\n"); return; }
    uart_open(o, baud);
    uint8_t junk[64];
    while (uart_take(junk, sizeof junk)) {}
    for (int i = 3; i < argc; i++) {
        if (i > 3) uart_write((const uint8_t *)" ", 1);
        uart_write((const uint8_t *)argv[i], strlen(argv[i]));
    }
    uart_write((const uint8_t *)"\r", 1);
    /* Collect until OK/ERROR or 3 s. */
    uint8_t buf[1024];
    size_t n = 0;
    uint32_t t0 = ms_ticks;
    while (ms_ticks - t0 < 3000 && n < sizeof buf) {
        service();
        n += uart_take(buf + n, sizeof buf - n);
        if (contains(buf, n, "OK\r\n") || contains(buf, n, "ERROR")) {
            wait_ms(20);
            n += uart_take(buf + n, sizeof buf - n);
            break;
        }
    }
    con_escaped(buf, n);
    con_printf("\r\n(%u bytes)\r\n", (unsigned)n);
}

static void cmd_bridge(int argc, char **argv) {
    if (argc < 3) { con_printf("usage: bridge <uart> <baud>\r\n"); return; }
    const uart_opt_t *o = find_uart(argv[1]);
    uint32_t baud = (uint32_t)strtoul(argv[2], NULL, 10);
    if (!o || !baud) { con_printf("unknown uart or baud (see: uarts)\r\n"); return; }
    uart_open(o, baud);
    con_printf("bridge to %s at %lu; Ctrl-] ends\r\n", o->name, baud);
    for (;;) {
        service();
        uint8_t buf[64];
        uint32_t n = tud_cdc_available() ? tud_cdc_read(buf, sizeof buf) : 0;
        for (uint32_t i = 0; i < n; i++) {
            if (buf[i] == 0x1D) { con_printf("\r\nbridge ended\r\n"); return; }
            uart_write(&buf[i], 1);
        }
        size_t k = uart_take(buf, sizeof buf);
        if (k) con_write((const char *)buf, k);
    }
}


/* Bit-banged I2C on two open-drain-driven pins (external pull-ups assumed): address scan only. */
static pin_t i2c_scl, i2c_sda;
static void i2c_dly(void) { for (volatile int i = 0; i < 150; i++) {} }   /* ~100 kHz */
static void i2c_line(pin_t p, int high) {
    if (high) gpio_mode(p.port, p.pin, 0);                  /* release: pull-up takes it high */
    else { gpio_write(p.port, p.pin, 0); gpio_mode(p.port, p.pin, 1); }
}
static int i2c_scl_high(void) {
    i2c_line(i2c_scl, 1);
    for (int i = 0; i < 1000; i++) { if (gpio_read(i2c_scl.port, i2c_scl.pin)) return 1; i2c_dly(); }
    return 0;
}
static void i2c_start(void) {
    i2c_line(i2c_sda, 1); i2c_scl_high(); i2c_dly();
    i2c_line(i2c_sda, 0); i2c_dly(); i2c_line(i2c_scl, 0); i2c_dly();
}
static void i2c_stop(void) {
    i2c_line(i2c_sda, 0); i2c_dly(); i2c_scl_high(); i2c_dly(); i2c_line(i2c_sda, 1); i2c_dly();
}
static int i2c_byte(uint8_t b) {   /* returns 1 on ACK */
    for (int i = 7; i >= 0; i--) {
        i2c_line(i2c_sda, (b >> i) & 1); i2c_dly();
        i2c_scl_high(); i2c_dly(); i2c_line(i2c_scl, 0);
    }
    i2c_line(i2c_sda, 1); i2c_dly();
    i2c_scl_high(); i2c_dly();
    int ack = !gpio_read(i2c_sda.port, i2c_sda.pin);
    i2c_line(i2c_scl, 0); i2c_dly();
    return ack;
}
static void cmd_i2cscan(int argc, char **argv) {
    if (!parse_pin(argc > 1 ? argv[1] : "PB8", &i2c_scl) || !parse_pin(argc > 2 ? argv[2] : "PB9", &i2c_sda)) {
        con_printf("usage: i2cscan [scl] [sda]   (default PB8 PB9)\r\n"); return;
    }
    gpio_write(i2c_scl.port, i2c_scl.pin, 0);
    gpio_write(i2c_sda.port, i2c_sda.pin, 0);
    if (!gpio_read(i2c_scl.port, i2c_scl.pin) || !gpio_read(i2c_sda.port, i2c_sda.pin))
        con_printf("note: a line reads low at rest (no pull-up, or busy)\r\n");
    /* Nine clocks free a slave stuck mid-byte. */
    for (int i = 0; i < 9; i++) { i2c_line(i2c_scl, 0); i2c_dly(); i2c_scl_high(); i2c_dly(); }
    i2c_stop();
    int found = 0;
    for (int a = 0x08; a < 0x78; a++) {
        i2c_start();
        int ack = i2c_byte((uint8_t)(a << 1));   /* write address only, then stop: no data */
        i2c_stop();
        if (ack) { con_printf("ACK at 0x%02x\r\n", a); found++; }
        service();
    }
    gpio_release(i2c_scl.port, i2c_scl.pin);
    gpio_release(i2c_sda.port, i2c_sda.pin);
    con_printf("%d device(s)\r\n", found);
}


static int i2c_read(int ack) {
    uint8_t b = 0;
    i2c_line(i2c_sda, 1);
    for (int i = 0; i < 8; i++) {
        i2c_dly(); i2c_scl_high(); i2c_dly();
        b = (uint8_t)((b << 1) | gpio_read(i2c_sda.port, i2c_sda.pin));
        i2c_line(i2c_scl, 0);
    }
    i2c_line(i2c_sda, !ack); i2c_dly();
    i2c_scl_high(); i2c_dly(); i2c_line(i2c_scl, 0);
    i2c_line(i2c_sda, 1);
    return b;
}

/* Read-only EEPROM dump on PB8/PB9: set the address pointer with ONE byte (0x00), then read
 * sequentially. One address byte is safe for both 24C01/02 (full address) and 24C32+ (only the
 * high byte; no data byte is ever sent, so nothing is written). Output: "aaaa: 32 hex bytes". */
static void cmd_eedump(int argc, char **argv) {
    uint32_t n = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 256;
    int dev = argc > 2 ? (int)strtol(argv[2], NULL, 0) : 0x50;
    if (n == 0 || n > 65536 || dev < 0x08 || dev > 0x77) { con_printf("usage: eedump [bytes<=65536] [addr]\r\n"); return; }
    parse_pin("PB8", &i2c_scl);
    parse_pin("PB9", &i2c_sda);
    gpio_write(i2c_scl.port, i2c_scl.pin, 0);
    gpio_write(i2c_sda.port, i2c_sda.pin, 0);
    for (int i = 0; i < 9; i++) { i2c_line(i2c_scl, 0); i2c_dly(); i2c_scl_high(); i2c_dly(); }
    i2c_stop();
    i2c_start();
    int ok = i2c_byte((uint8_t)(dev << 1)) && i2c_byte(0x00);
    if (ok) { i2c_start(); ok = i2c_byte((uint8_t)((dev << 1) | 1)); }   /* repeated start, read */
    if (!ok) {
        i2c_stop();
        con_printf("no ACK from 0x%02x\r\n", dev);
    } else {
        char line[8 + 32 * 2 + 4];
        for (uint32_t a = 0; a < n; a += 32) {
            int k = sprintf(line, "%04lx: ", (unsigned long)a);
            for (uint32_t j = 0; j < 32 && a + j < n; j++)
                k += sprintf(line + k, "%02x", i2c_read(a + j + 1 < n));
            line[k++] = '\r'; line[k++] = '\n';
            con_write(line, (size_t)k);
            service();
        }
        i2c_stop();
        con_printf("eedump done, %lu bytes\r\n", (unsigned long)n);
    }
    gpio_release(i2c_scl.port, i2c_scl.pin);
    gpio_release(i2c_sda.port, i2c_sda.pin);
}

/* Bit-banged SPI mode 0 on SCK PA5, MISO PA6, MOSI PA7: read the JEDEC ID (0x9F), nothing else. */
static void cmd_spiid(int argc, char **argv) {
    pin_t cs;
    if (argc < 2 || !parse_pin(argv[1], &cs)) { con_printf("usage: spiid <cs pin>   (SCK PA5 MISO PA6 MOSI PA7)\r\n"); return; }
    const int SCK = 5, MISO = 6, MOSI = 7;
    gpio_write(cs.port, cs.pin, 1); gpio_mode(cs.port, cs.pin, 1);
    gpio_write(0, SCK, 0); gpio_mode(0, SCK, 1);
    gpio_write(0, MOSI, 0); gpio_mode(0, MOSI, 1);
    gpio_mode(0, MISO, 0);
    wait_ms(1);
    gpio_write(cs.port, cs.pin, 0);
    uint8_t out[4] = {0x9F, 0, 0, 0}, in[4] = {0};
    for (int k = 0; k < 4; k++) {
        for (int i = 7; i >= 0; i--) {
            gpio_write(0, MOSI, (out[k] >> i) & 1);
            for (volatile int d = 0; d < 20; d++) {}
            gpio_write(0, SCK, 1);
            in[k] = (uint8_t)((in[k] << 1) | gpio_read(0, MISO));
            for (volatile int d = 0; d < 20; d++) {}
            gpio_write(0, SCK, 0);
        }
    }
    gpio_write(cs.port, cs.pin, 1);
    gpio_release(0, SCK); gpio_release(0, MOSI); gpio_release(0, MISO);
    gpio_release(cs.port, cs.pin);
    con_printf("JEDEC ID with CS P%c%d: %02x %02x %02x%s\r\n", "ABCD"[cs.port], cs.pin, in[1], in[2], in[3],
               (in[1] == 0xFF || in[1] == 0x00) ? " (nothing answered)" : "");
}



/* One Modbus RTU read on the RS485 port: USART6 (PC6 TX, PC7 RX), PB12 low = transmit.
 * Read function codes only (1-4): mb <unit> <fc> <addr> <count> [baud] */
static uint16_t mb_crc(const uint8_t *d, size_t n) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
    }
    return crc;
}
static void cmd_mb(int argc, char **argv) {
    if (argc < 5) { con_printf("usage: mb <unit> <fc 1-4> <addr> <count> [baud]\r\n"); return; }
    uint32_t unit = strtoul(argv[1], NULL, 0), fc = strtoul(argv[2], NULL, 0);
    uint32_t addr = strtoul(argv[3], NULL, 0), count = strtoul(argv[4], NULL, 0);
    uint32_t baud = argc > 5 ? strtoul(argv[5], NULL, 10) : 9600;
    if (unit < 1 || unit > 247 || fc < 1 || fc > 4 || addr > 0xFFFF || count < 1 || count > 125) {
        con_printf("read function codes 1-4 only; unit 1-247, count 1-125\r\n"); return;
    }
    const uart_opt_t *o = find_uart("usart6");
    uart_open(o, baud);
    uint8_t req[8] = {(uint8_t)unit, (uint8_t)fc, (uint8_t)(addr >> 8), (uint8_t)addr, (uint8_t)(count >> 8), (uint8_t)count};
    uint16_t crc = mb_crc(req, 6);
    req[6] = (uint8_t)crc; req[7] = (uint8_t)(crc >> 8);
    uint8_t junk[64];
    while (uart_take(junk, sizeof junk)) {}
    gpio_write(1, 12, 0); gpio_mode(1, 12, 1);      /* PB12 low: transmit */
    uart_write(req, sizeof req);                    /* returns after TC: the last stop bit is out */
    gpio_release(1, 12);                            /* the board's pull-up: receive */
    uint32_t t_sent = ms_ticks;
    uint8_t rep[260];
    size_t n = 0;
    uint32_t last = ms_ticks;
    while (ms_ticks - t_sent < 1000) {
        size_t k = uart_take(rep + n, sizeof rep - n);
        if (k) { n += k; last = ms_ticks; }
        else if (n && ms_ticks - last > 5) break;   /* 3.5 chars at 9600 is 4 ms */
        service();
    }
    uart_close();
    con_printf("request %02x %02x %02x %02x %02x %02x %02x %02x\r\nreply  ", req[0], req[1], req[2], req[3], req[4], req[5], req[6], req[7]);
    for (size_t i = 0; i < n; i++) con_printf(" %02x", rep[i]);
    int ok = n >= 5 && mb_crc(rep, n - 2) == (uint16_t)(rep[n - 2] | (rep[n - 1] << 8));
    con_printf("%s  (%u bytes, last one %lu ms after the request)\r\n", n ? (ok ? "  CRC ok" : "  CRC BAD") : " (none)",
               (unsigned)n, (unsigned long)(n ? last - t_sent : 0));
}

/* Send a text again and again on a USART for a while, optionally holding a pin at a level
 * (an RS485 direction pin) only while sending: tx <uart> <baud> <ms> <text> [pin level] */
static void cmd_tx(int argc, char **argv) {
    const uart_opt_t *o = argc > 4 ? find_uart(argv[1]) : NULL;
    pin_t de;
    int use_de = argc > 6 && parse_pin(argv[5], &de);
    if (!o || (argc > 6 && !use_de)) { con_printf("usage: tx <uart> <baud> <ms> <text> [pin 0|1]\r\n"); return; }
    uint32_t baud = (uint32_t)strtoul(argv[2], NULL, 10), ms = (uint32_t)strtoul(argv[3], NULL, 10);
    uart_open(o, baud);
    uint32_t sent = 0, heard = 0, t0 = ms_ticks;
    while (ms_ticks - t0 < ms) {
        if (use_de) { gpio_write(de.port, de.pin, argv[6][0] == '1'); gpio_mode(de.port, de.pin, 1); }
        uart_write((const uint8_t *)argv[4], strlen(argv[4]));
        uart_write((const uint8_t *)"\r\n", 2);
        if (use_de) gpio_release(de.port, de.pin);
        sent++;
        wait_ms(20);
        uint8_t junk[64];
        size_t n;
        while ((n = uart_take(junk, sizeof junk)) != 0) heard += (uint32_t)n;
    }
    uart_close();
    con_printf("sent %lu lines, heard %lu bytes back\r\n", (unsigned long)sent, (unsigned long)heard);
}

/* Send a marker on a USART and show what comes back (for a loopback wire, or an echoing device). */
static void cmd_loop(int argc, char **argv) {
    uint32_t baud = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 10) : 9600;
    int all = argc < 2 || strcmp(argv[1], "all") == 0;
    for (size_t i = 0; i < NUARTS; i++) {
        if (!all && strcmp(argv[1], uarts[i].name) != 0) continue;
        uart_open(&uarts[i], baud);
        wait_ms(5);
        uint8_t junk[64];
        while (uart_take(junk, sizeof junk)) {}
        static const char marker[] = "LOOP-7e3\r\n";
        uart_write((const uint8_t *)marker, sizeof marker - 1);
        wait_ms(100);
        uint8_t got[64];
        size_t n = uart_take(got, sizeof got);
        int same = n >= sizeof marker - 1 && contains(got, n, "LOOP-7e3");
        if (n || !all) {
            con_printf("%s %-8s: %u bytes back: ", same ? "LOOP" : "    ", uarts[i].name, (unsigned)n);
            con_escaped(got, n);
            con_printf("\r\n");
        }
        uart_close();
    }
    con_printf("loop done\r\n");
}

static void dispatch(char *line) {
    char *argv[12];
    int argc = 0;
    for (char *t = strtok(line, " \t"); t && argc < 12; t = strtok(NULL, " \t")) argv[argc++] = t;
    if (argc == 0) return;
    const char *c = argv[0];
    if (!strcmp(c, "help") || !strcmp(c, "?")) cmd_help();
    else if (!strcmp(c, "info")) cmd_info();
    else if (!strcmp(c, "pins")) cmd_pins();
    else if (!strcmp(c, "watch")) cmd_watch(argc, argv);
    else if (!strcmp(c, "blink")) cmd_blink(argc, argv);
    else if (!strcmp(c, "out")) cmd_out(argc, argv);
    else if (!strcmp(c, "uarts")) cmd_uarts();
    else if (!strcmp(c, "scan")) cmd_scan(argc, argv);
    else if (!strcmp(c, "at")) cmd_at(argc, argv);
    else if (!strcmp(c, "bridge")) cmd_bridge(argc, argv);
    else if (!strcmp(c, "close")) { uart_close(); con_printf("closed\r\n"); }
    else if (!strcmp(c, "i2cscan")) cmd_i2cscan(argc, argv);
    else if (!strcmp(c, "eedump")) cmd_eedump(argc, argv);
    else if (!strcmp(c, "spiid")) cmd_spiid(argc, argv);
    else if (!strcmp(c, "loop")) cmd_loop(argc, argv);
    else if (!strcmp(c, "tx")) cmd_tx(argc, argv);
    else if (!strcmp(c, "mb")) cmd_mb(argc, argv);
    else if (!strcmp(c, "dfu")) {
        con_printf("restarting into the ROM bootloader\r\n");
        wait_ms(100);
        boot_request = BOOT_MAGIC;
        NVIC_SystemReset();
    } else if (!strcmp(c, "reset")) { wait_ms(100); NVIC_SystemReset(); }
    else con_printf("unknown command: %s (try help)\r\n", c);
}

static void console_poll(void) {
    static char line[160];
    static size_t len;
    while (tud_cdc_available()) {
        char ch;
        tud_cdc_read(&ch, 1);
        if (ch == '\r' || ch == '\n') {
            if (ch == '\n' && len == 0) continue;
            con_printf("\r\n");
            line[len] = 0;
            dispatch(line);
            len = 0;
            con_printf("> ");
        } else if (ch == 0x7F || ch == 0x08) {
            if (len) { len--; con_printf("\b \b"); }
        } else if (len < sizeof line - 1 && ch >= 0x20) {
            line[len++] = ch;
            con_write(&ch, 1);
        }
    }
}

/* ---------------------------------------------------------------- main --- */

void OTG_FS_IRQHandler(void) { tud_int_handler(0); }

int main(void) {
    if (boot_request == BOOT_MAGIC) {
        boot_request = 0;
        jump_to_rom_bootloader();
    }
    boot_request = 0;

    /* We may have been started by the ROM bootloader (DFU "leave"): system memory can be
     * mapped at 0, and its peripherals may still be running. Take everything back. */
    __disable_irq();
    SysTick->CTRL = 0;
    for (int i = 0; i < 8; i++) { NVIC->ICER[i] = 0xFFFFFFFF; NVIC->ICPR[i] = 0xFFFFFFFF; }
    SCB->VTOR = FLASH_BASE;
    RCC->AHB2RSTR |= RCC_AHB2RSTR_OTGFSRST;
    RCC->AHB2RSTR &= ~RCC_AHB2RSTR_OTGFSRST;
    __enable_irq();

    clock_init();
    SysTick_Config(SystemCoreClock / 1000);

    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_GPIOCEN
                  | RCC_AHB1ENR_GPIODEN | RCC_AHB1ENR_GPIOHEN;
    (void)RCC->AHB1ENR;

    /* USB OTG FS on PA11 (DM) / PA12 (DP), AF10. */
    gpio_af(0, 11, 10);
    gpio_af(0, 12, 10);
    gpio_speed(0, 11, 3);
    gpio_speed(0, 12, 3);
    gpio_mode(0, 11, 2);
    gpio_mode(0, 12, 2);
    RCC->AHB2ENR |= RCC_AHB2ENR_OTGFSEN;
    (void)RCC->AHB2ENR;
    NVIC_SetPriority(OTG_FS_IRQn, 2);

    tusb_rhport_init_t dev_init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};
    tusb_init(BOARD_TUD_RHPORT, &dev_init);

    for (;;) {
        service();
        console_poll();
    }
}
