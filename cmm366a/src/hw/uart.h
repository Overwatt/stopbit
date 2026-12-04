/* uart.h — the serial links: USART2 to the WiFi module (PA2 TX, PA3 RX), and the controller's
 * line on USART6 (RS485) or USART3 (RS232). Receive and transmit are interrupt
 * driven through rings; nothing here blocks. */
#ifndef UART_H
#define UART_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The WiFi module. */
void   mod_uart_init(uint32_t baud);
void   mod_uart_baud(uint32_t baud);                   /* waits for queued bytes to go first */
size_t mod_uart_read(uint8_t *d, size_t max);
size_t mod_uart_write(const uint8_t *d, size_t n);     /* all of it, or 0 if there's no room */
size_t mod_uart_room(void);
uint32_t mod_uart_errors(void);                        /* overrun, framing, noise; lost bytes */

/* The controller's line: one port at a time, RS485 (USART6: PC6 TX, PC7 RX; PB12 low =
 * transmit) or RS232 (USART3: PB10 TX, PB11 RX). The port not in use is off and its pins are
 * inputs with pull-ups; the RS485 transceiver stays in receive (PB12 high) except while the
 * RS485 port sends. format: 0 = 8N1, 1 = 8E1, 2 = 8O1, 3 = 8N2 (config.h's CFG_8N1..). */
enum { LINE_RS485, LINE_RS232 };                       /* config.h's CFG_LINE_RS485, CFG_LINE_RS232 */
void     line_init(int port, uint32_t baud, int format); /* switches port, or sets speed and format;
                                                          either way the rings are emptied */
size_t   line_read(uint8_t *d, size_t max);
size_t   line_write(const uint8_t *d, size_t n);       /* all or 0; RS485: drives PB12 low, and
                                                          back high from the interrupt at the end
                                                          of the last stop bit */
bool     line_tx_idle(void);                           /* nothing queued, the last stop bit sent */
uint32_t line_quiet_us(void);                          /* since the last byte heard (or sent) */
uint32_t line_errors(void);                            /* overrun, framing, noise, parity, ring full */
int      line_port(void);                              /* LINE_RS485 or LINE_RS232 */
void     line_counts(uint32_t *sent, uint32_t *heard); /* bytes since start, whichever port */

#endif
