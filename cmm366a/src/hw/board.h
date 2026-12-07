/* board.h — the CMM366A-WiFi board: clocks, time, pins, LEDs, module power, watchdog, and the
 * restart into the ROM bootloader (USB DFU). Pin facts are in NOTES.md ("Pin map").
 *
 * PC0 (the relay, active high, held low by a pull-down) is an input from reset until main
 * enables it, only while relay_control is on. PC8 (the USB host port's 5 V, low = on) is driven
 * high (off) by board_init; main then sets it from usb_power.
 * PA6 and PA7 (the inputs, held high by pull-ups on the board, low while their contact is
 * closed to B-) are inputs, never driven. */
#ifndef BOARD_H
#define BOARD_H
#include <stdbool.h>
#include <stdint.h>

#define BOARD_PCLK1 30000000u            /* APB1: USART2, USART3 */
#define BOARD_PCLK2 60000000u            /* APB2: USART6 */

void     board_init(void);                /* call first: clocks, SysTick, TIM2, GPIO */
uint32_t board_ms(void);                  /* since start, wraps after 49 days */
uint32_t board_us(void);                  /* free-running microseconds from TIM2 (wraps after 71 min) */
bool     board_hse_ok(void);              /* the 8 MHz crystal started */

enum { LED_ALARM, LED_WIFI, LED_LINK, LED_RS232, LED_POWER, LED_RS485, LED_USB, LED_COUNT };
void board_led(int led, bool on);

void board_module_power(bool on);         /* PB0: the WiFi module's supply */
void board_rs485_transmit(bool on);       /* PB12: low = transmit (used by uart.c) */
/* PC0, the relay. Only main.c calls these (tests/host.sh checks). */
void board_relay_enable(bool on);         /* true: PC0 an output, low (off); false: low, then an input */
void board_relay(bool on);                /* drives PC0 while enabled; does nothing otherwise */
/* PC8, the USB host port's (type A) 5 V: low while on, high while off. Only main.c calls it
 * (tests/host.sh checks). */
void board_usb_power(bool on);
/* The inputs: n 0 (INPUT1, terminal 3, PA6) or 1 (INPUT2, terminal 4, PA7). True while the
 * contact is closed (the pin low); false for any other n. Read only. */
bool board_input(int n);

void board_watchdog_start(void);          /* independent watchdog, about 2 s */
void board_watchdog_feed(void);

const char *board_reset_cause(void);      /* why we last started: "watchdog", "power-on", ... */
void board_uid(uint8_t out[12]);          /* the chip's unique ID (96 bits); private: never print it */
/* RTC backup registers BKP0R..BKP19R (i 0 to 19; others read 0, write nothing): kept through
 * resets, the watchdog, DFU and reflashing, and through power cuts while VBAT or the supercap
 * holds. */
uint32_t board_bkp_read(int i);
void     board_bkp_write(int i, uint32_t v);
void board_dfu(void);                     /* restart into the ROM bootloader, through the loader (BKP_REQ); doesn't return */
void board_reset(void);                   /* restart on purpose: clears the crash count first; doesn't return */
/* Call at the very top of main(), before anything else: this image's vector table, and the reset
 * cause the loader kept. */
void board_early(void);

#endif
