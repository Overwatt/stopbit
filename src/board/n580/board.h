/*
 * board.h - Hardware configuration for the USR-N580 (STM32H750VBT6).
 *
 * Parts: STM32H750VBT6 (LQFP100, Cortex-M7, 25 MHz HSE); 8 RS485 ports on
 * TI SN65HVD75 transceivers; Micrel KSZ8863RLL 3-port Ethernet switch (two
 * jacks, and an RMII port to the processor fixed at 100 Mb/s full duplex);
 * external flash 2 x GigaDevice GD25Q16E (QSPI bank 2 and SPI4), as on the
 * N540. Pins are from the stock firmware's own tables.
 */
#ifndef BOARD_H
#define BOARD_H

#include "stm32h7xx_hal.h"

#define BOARD_HSE_VALUE_HZ      25000000U
#define BOARD_SYSCLK_HZ         400000000U

/* The two case lights, both active low (lit when the pin is low; stock idles both high =
 * off), as found in the stock firmware: STATUS on PA4 (Stopbit's heartbeat; steady in the
 * loader) and LINK on PA5 (on with a link, a flicker for traffic). PA3 is not a case light:
 * stock pulses it only while updating. */
#define BOARD_LED_PORT          GPIOA
#define BOARD_LED_PIN           GPIO_PIN_4
#define BOARD_LED_ACTIVE_LOW    1
#define BOARD_LINK_LED_PORT     GPIOA
#define BOARD_LINK_LED_PIN      GPIO_PIN_5
#define BOARD_LINK_LED_ACTIVE_LOW 1
#define BOARD_LOADER_LED_ON     1            /* the loader lights STATUS steadily, so it shows apart from the app */

/* Reload button: to ground, pull-up in the chip (stock reload.c). */
#define BOARD_BUTTON_PORT       GPIOA
#define BOARD_BUTTON_PIN        GPIO_PIN_8

/* ---- Console: the micro-USB ("USB TO TTL") is a WCH CH340C wired to LPUART1 (stock
 * configures it so). The kernel clock is APB4 (the reset default of D3CCIPR). */
#define BOARD_CONSOLE_UART          LPUART1
#define BOARD_CONSOLE_IRQn          LPUART1_IRQn
#define BOARD_CONSOLE_IRQ_HANDLER   LPUART1_IRQHandler
#define BOARD_CONSOLE_CLK_EN()      __HAL_RCC_LPUART1_CLK_ENABLE()
#define BOARD_CONSOLE_PORT          GPIOB
#define BOARD_CONSOLE_TX_PIN        GPIO_PIN_6
#define BOARD_CONSOLE_RX_PIN        GPIO_PIN_7
#define BOARD_CONSOLE_AF            GPIO_AF8_LPUART

/* ---- RS485 ports ---------------------------------------------------------
 * Eight half-duplex ports. DE is each UART's RTS/DE pin on the same AF as
 * TX/RX, except where DE_SOFT is 1: the pin is a plain GPIO, driven by software.
 * APB2 is 1 for the UARTs clocked from APB2 (USART1, USART6).
 * Port N is terminal N. Stock's own port table lists UART8 and USART6 the other way round;
 * measured 2026-12-01 with an adapter on each terminal: terminal 6 is UART8, terminal 8 is
 * USART6. */
#define BOARD_RS485_PORT_COUNT  8

/* --- Port 1 = USART1. --- */
#define RS485_1_NAME            "USART1"
#define RS485_1_UART            USART1
#define RS485_1_IRQn            USART1_IRQn
#define RS485_1_IRQ_HANDLER     USART1_IRQHandler
#define RS485_1_UART_CLK_EN()   __HAL_RCC_USART1_CLK_ENABLE()
#define RS485_1_TX_PORT         GPIOA
#define RS485_1_TX_PIN          GPIO_PIN_9
#define RS485_1_RX_PORT         GPIOA
#define RS485_1_RX_PIN          GPIO_PIN_10
#define RS485_1_AF              GPIO_AF7_USART1
#define RS485_1_DE_PORT         GPIOA
#define RS485_1_DE_PIN          GPIO_PIN_12
#define RS485_1_DE_SOFT         0
#define RS485_1_APB2            1

/* --- Port 2 = USART2. --- */
#define RS485_2_NAME            "USART2"
#define RS485_2_UART            USART2
#define RS485_2_IRQn            USART2_IRQn
#define RS485_2_IRQ_HANDLER     USART2_IRQHandler
#define RS485_2_UART_CLK_EN()   __HAL_RCC_USART2_CLK_ENABLE()
#define RS485_2_TX_PORT         GPIOD
#define RS485_2_TX_PIN          GPIO_PIN_5
#define RS485_2_RX_PORT         GPIOD
#define RS485_2_RX_PIN          GPIO_PIN_6
#define RS485_2_AF              GPIO_AF7_USART2
#define RS485_2_DE_PORT         GPIOD
#define RS485_2_DE_PIN          GPIO_PIN_4
#define RS485_2_DE_SOFT         0
#define RS485_2_APB2            0

/* --- Port 3 = USART3. --- */
#define RS485_3_NAME            "USART3"
#define RS485_3_UART            USART3
#define RS485_3_IRQn            USART3_IRQn
#define RS485_3_IRQ_HANDLER     USART3_IRQHandler
#define RS485_3_UART_CLK_EN()   __HAL_RCC_USART3_CLK_ENABLE()
#define RS485_3_TX_PORT         GPIOD
#define RS485_3_TX_PIN          GPIO_PIN_8
#define RS485_3_RX_PORT         GPIOD
#define RS485_3_RX_PIN          GPIO_PIN_9
#define RS485_3_AF              GPIO_AF7_USART3
#define RS485_3_DE_PORT         GPIOD
#define RS485_3_DE_PIN          GPIO_PIN_12
#define RS485_3_DE_SOFT         0
#define RS485_3_APB2            0

/* --- Port 4 = UART4. --- */
#define RS485_4_NAME            "UART4"
#define RS485_4_UART            UART4
#define RS485_4_IRQn            UART4_IRQn
#define RS485_4_IRQ_HANDLER     UART4_IRQHandler
#define RS485_4_UART_CLK_EN()   __HAL_RCC_UART4_CLK_ENABLE()
#define RS485_4_TX_PORT         GPIOD
#define RS485_4_TX_PIN          GPIO_PIN_1
#define RS485_4_RX_PORT         GPIOD
#define RS485_4_RX_PIN          GPIO_PIN_0
#define RS485_4_AF              GPIO_AF8_UART4
#define RS485_4_DE_PORT         GPIOA
#define RS485_4_DE_PIN          GPIO_PIN_15
#define RS485_4_DE_SOFT         0
#define RS485_4_APB2            0

/* --- Port 5 = UART5. --- */
#define RS485_5_NAME            "UART5"
#define RS485_5_UART            UART5
#define RS485_5_IRQn            UART5_IRQn
#define RS485_5_IRQ_HANDLER     UART5_IRQHandler
#define RS485_5_UART_CLK_EN()   __HAL_RCC_UART5_CLK_ENABLE()
#define RS485_5_TX_PORT         GPIOC
#define RS485_5_TX_PIN          GPIO_PIN_12
#define RS485_5_RX_PORT         GPIOD
#define RS485_5_RX_PIN          GPIO_PIN_2
#define RS485_5_AF              GPIO_AF8_UART5
#define RS485_5_DE_PORT         GPIOC
#define RS485_5_DE_PIN          GPIO_PIN_8
#define RS485_5_DE_SOFT         0
#define RS485_5_APB2            0

/* --- Port 6 = UART8 (terminal 6). --- */
#define RS485_6_NAME            "UART8"
#define RS485_6_UART            UART8
#define RS485_6_IRQn            UART8_IRQn
#define RS485_6_IRQ_HANDLER     UART8_IRQHandler
#define RS485_6_UART_CLK_EN()   __HAL_RCC_UART8_CLK_ENABLE()
#define RS485_6_TX_PORT         GPIOE
#define RS485_6_TX_PIN          GPIO_PIN_1
#define RS485_6_RX_PORT         GPIOE
#define RS485_6_RX_PIN          GPIO_PIN_0
#define RS485_6_AF              GPIO_AF8_UART8
#define RS485_6_DE_PORT         GPIOD
#define RS485_6_DE_PIN          GPIO_PIN_15
#define RS485_6_DE_SOFT         0
#define RS485_6_APB2            0

/* --- Port 7 = UART7. Its DE pins are not in this package: PE14 as a GPIO. --- */
#define RS485_7_NAME            "UART7"
#define RS485_7_UART            UART7
#define RS485_7_IRQn            UART7_IRQn
#define RS485_7_IRQ_HANDLER     UART7_IRQHandler
#define RS485_7_UART_CLK_EN()   __HAL_RCC_UART7_CLK_ENABLE()
#define RS485_7_TX_PORT         GPIOB
#define RS485_7_TX_PIN          GPIO_PIN_4
#define RS485_7_RX_PORT         GPIOB
#define RS485_7_RX_PIN          GPIO_PIN_3
#define RS485_7_AF              GPIO_AF11_UART7
#define RS485_7_DE_PORT         GPIOE
#define RS485_7_DE_PIN          GPIO_PIN_14
#define RS485_7_DE_SOFT         1
#define RS485_7_APB2            0

/* --- Port 8 = USART6 (terminal 8). Its DE pins (PG8/PG12) are not in this package: PE12 as a GPIO. --- */
#define RS485_8_NAME            "USART6"
#define RS485_8_UART            USART6
#define RS485_8_IRQn            USART6_IRQn
#define RS485_8_IRQ_HANDLER     USART6_IRQHandler
#define RS485_8_UART_CLK_EN()   __HAL_RCC_USART6_CLK_ENABLE()
#define RS485_8_TX_PORT         GPIOC
#define RS485_8_TX_PIN          GPIO_PIN_6
#define RS485_8_RX_PORT         GPIOC
#define RS485_8_RX_PIN          GPIO_PIN_7
#define RS485_8_AF              GPIO_AF7_USART6
#define RS485_8_DE_PORT         GPIOE
#define RS485_8_DE_PIN          GPIO_PIN_12
#define RS485_8_DE_SOFT         1
#define RS485_8_APB2            1

/* Default serial parameters for each RS485 port (changeable at runtime). */
#define RS485_DEFAULT_BAUD      9600U
#define RS485_DEFAULT_WORDLEN   UART_WORDLENGTH_8B
#define RS485_DEFAULT_STOPBITS  UART_STOPBITS_1
#define RS485_DEFAULT_PARITY    UART_PARITY_NONE

/* ---- Ethernet: KSZ8863 switch, RMII to the processor ---------------------- */
#define BOARD_ETH_SWITCH        1
#define BOARD_ETH_PHY_ADDRESS   0x01

#define BOARD_ETH_PINS_A  (GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_7)     /* REF_CLK MDIO CRS_DV */
#define BOARD_ETH_PINS_B  (GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_13)  /* TX_EN TXD0 TXD1 */
#define BOARD_ETH_PINS_C  (GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_5)     /* MDC RXD0 RXD1 */

/* The switch's reset, active low, idle high (as stock drives it). Found on 2026-12-01: after
 * the stock firmware's update-and-reboot the switch answered no MDIO address, and a 20 ms low
 * pulse on this pin brought it back. */
#define BOARD_ETH_RESET_PORT    GPIOD
#define BOARD_ETH_RESET_PIN     GPIO_PIN_13

/* Outputs at start, at the stock firmware's idle levels: { port, high, low }.
 * PA4 and PA5 are the case lights (high = off). PA6, PB10 and PE15 are hardware-version straps
 * stock reads once at start and then leaves low as outputs; PA3 is stock's update pulse.
 * PC10 is the watchdog (wdt.h). */
#define BOARD_IDLE_OUTPUTS \
    { GPIOA, GPIO_PIN_4 | GPIO_PIN_5, GPIO_PIN_3 | GPIO_PIN_6 | GPIO_PIN_12 | GPIO_PIN_15 }, \
    { GPIOB, 0, GPIO_PIN_10 }, \
    { GPIOC, 0, GPIO_PIN_8 }, \
    { GPIOD, GPIO_PIN_13, GPIO_PIN_4 | GPIO_PIN_12 | GPIO_PIN_15 }, \
    { GPIOE, GPIO_PIN_4, GPIO_PIN_12 | GPIO_PIN_14 | GPIO_PIN_15 },
#define BOARD_IDLE_CLOCKS() do { __HAL_RCC_GPIOA_CLK_ENABLE(); __HAL_RCC_GPIOB_CLK_ENABLE(); \
                                 __HAL_RCC_GPIOC_CLK_ENABLE(); __HAL_RCC_GPIOD_CLK_ENABLE(); \
                                 __HAL_RCC_GPIOE_CLK_ENABLE(); } while (0)

#endif /* BOARD_H */
