/*
 * uart485.h — Interrupt-driven UARTs for the RS485 ports (4 or 8).
 * Direction control: the UART drives each transceiver's DE pin (high = transmit)
 * with its hardware driver-enable feature; see HARDWARE.md. Ports 6 and 7 of the
 * N580 drive DE from software (RS485_n_DE_SOFT in its board file).
 */
#ifndef UART485_H
#define UART485_H
#include "cfg.h"

typedef struct {
    uint32_t rx_bytes, tx_bytes;
    uint32_t parity, framing, noise, overrun;   /* line errors */
    uint32_t rx_lost;                           /* RX ring full */
    uint32_t echo_dropped;
} uart_stats_t;

extern volatile uart_stats_t g_uart[PORTS];

void   uart485_init(void);                      /* once, after eth_init (D2 SRAM) */
void   uart485_open(int p, const port_cfg_t *c);
void   uart485_close(int p);
size_t uart485_rx_avail(int p);
size_t uart485_read(int p, uint8_t *buf, size_t n);
uint32_t uart485_rx_idle_us(int p);             /* since the last received byte */
size_t uart485_tx_room(int p);
size_t uart485_write(int p, const uint8_t *buf, size_t n);
/* Names the UART and its pins ("PA9"); each buffer holds 8. */
const char *uart485_pins(int p, char *tx, char *rx, char *de);
bool   uart485_tx_idle(int p);                  /* ring and shifter empty */
#endif
