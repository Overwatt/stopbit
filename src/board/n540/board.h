/*
 * board.h — Hardware configuration for the USR-N540 (STM32H750VBT6).
 *
 * ============================= READ THIS ===================================
 * Every pin assignment below marked TODO(dump) is a PLACEHOLDER GUESS. The
 * board has not been reverse-engineered yet. These values are here so the
 * drivers compile and the architecture is complete; they are almost
 * certainly WRONG for the real hardware.
 *
 * When we dump the firmware / buzz out the board, this is the ONE file to
 * correct. Nothing else in the codebase hard-codes a pin. Replace the
 * placeholders, rebuild, done.
 *
 * Known-good facts (from the chip markings and the pusr.com datasheet):
 *   - MCU:   STM32H750VBT6, LQFP100 package, Cortex-M7
 *   - HSE:   25 MHz crystal (visible on the board, marked "25.0")
 *   - Flash: 128 KB internal + 4 MB external (2x GigaDevice GD25Q16, 2 MB each)
 *   - 4x RS485 ports via TI SN65HVD75 transceivers (DE pin3, RE# pin2)
 *   - 1x 10/100 Ethernet: IC Plus IP101GRI RMII PHY + OUYCORE FC1680C magnetics
 *     (the PHY makes the 50 MHz RMII ref-clock from its own 25 MHz crystal)
 * ===========================================================================
 */
#ifndef BOARD_H
#define BOARD_H

#include "stm32h7xx_hal.h"

/* ---- Clock ---------------------------------------------------------------
 * HSE is the 25 MHz crystal. Target SYSCLK is 400 MHz (the operating point
 * pusr.com lists for this product). PLL math lives in system_clock.c.
 */
#define BOARD_HSE_VALUE_HZ      25000000U
#define BOARD_SYSCLK_HZ         400000000U

/* ---- Status LED(s) -------------------------------------------------------
 * TODO(dump): real LED port/pin unknown. The board has several LEDs
 * (power, link, per-port activity). This is the "heartbeat" LED.
 */
#define BOARD_LED_PORT          GPIOA        /* stock blinks PA3 */
#define BOARD_LED_PIN           GPIO_PIN_3
#define BOARD_LED_ACTIVE_LOW    0

/* Reload button: to ground, pull-up in the chip (stock reload.c). */
#define BOARD_BUTTON_PORT       GPIOA
#define BOARD_BUTTON_PIN        GPIO_PIN_8

/* ---- RS485 ports ---------------------------------------------------------
 * Four half-duplex RS485 ports. Each is a USART/UART plus a GPIO "driver
 * enable" (DE) line: drive DE high to transmit, low to receive.
 *
 * Per port we need: the UART peripheral, its TX/RX pins + alternate-function
 * number, and the DE GPIO. All TODO(dump) until reverse-engineered. The pins
 * chosen here deliberately avoid the standard RMII Ethernet pins (see below)
 * so the placeholder config is at least internally consistent.
 */
#define BOARD_RS485_PORT_COUNT  4

/* Ports and DE pins are from the stock firmware's own per-port table (see
 * HARDWARE.md). DE is each UART's RTS/DE pin, on the same AF as TX/RX. */

/* --- Port 1 = USART1 --- */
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

/* --- Port 2 = USART2 --- */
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

/* --- Port 3 = USART3 --- */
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

/* --- Port 4 = UART4 --- */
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

/* Default serial parameters for each RS485 port (changeable at runtime). */
#define RS485_DEFAULT_BAUD      9600U
#define RS485_DEFAULT_WORDLEN   UART_WORDLENGTH_8B
#define RS485_DEFAULT_STOPBITS  UART_STOPBITS_1
#define RS485_DEFAULT_PARITY    UART_PARITY_NONE

/* ---- Ethernet (RMII) -----------------------------------------------------
 * The H750 has a MAC but no PHY; there is an external 10/100 PHY on the
 * board (model TBD — commonly LAN8720A, RTL8201, or DP83848). The pins below
 * are the STANDARD RMII mapping on AF11; TODO(dump) to confirm against the
 * real routing, and set the PHY address + model once identified.
 */
/* PHY: IC Plus IP101GRI (RMII). Standard IEEE-802.3 PHY → generic/LAN8742-style
 * HAL+LwIP driver via MDIO. Address is strap-set (IP101G default 0x01).
 * TODO: confirm by MDIO-scan once Ethernet is up. */
#define BOARD_ETH_PHY_ADDRESS   0x01          /* tried first; eth_mac.c scans the rest */

#define BOARD_ETH_PINS_A  (GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_7)     /* REF_CLK MDIO CRS_DV */
#define BOARD_ETH_PINS_B  (GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_13)  /* TX_EN TXD0 TXD1 */
#define BOARD_ETH_PINS_C  (GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_5)     /* MDC RXD0 RXD1 */

/* RMII signal pins — CONFIRMED by a working link
 * (all AF11, GPIOA/B/C only):
 *   REF_CLK = PA1    TX_EN = PB11
 *   CRS_DV  = PA7    TXD0  = PB12
 *   RXD0    = PC4    TXD1  = PB13
 *   RXD1    = PC5    MDIO  = PA2  (SMI, AF11)
 *                    MDC   = PC1  (SMI)
 * These are the exact pins the vendor firmware uses; HAL ETH GPIO init
 * (milestone 3) will configure precisely these.                          */

/* Outputs at start, at the stock firmware's idle levels: { port, high, low }.
 * PC10 is the watchdog (wdt.h). */
#define BOARD_IDLE_OUTPUTS \
    { GPIOA, GPIO_PIN_4 | GPIO_PIN_5, GPIO_PIN_3 | GPIO_PIN_12 | GPIO_PIN_15 }, \
    { GPIOC, 0, GPIO_PIN_8 }, \
    { GPIOD, GPIO_PIN_13, GPIO_PIN_4 | GPIO_PIN_12 | GPIO_PIN_15 }, \
    { GPIOE, GPIO_PIN_4, GPIO_PIN_12 | GPIO_PIN_14 },
#define BOARD_IDLE_CLOCKS() do { __HAL_RCC_GPIOA_CLK_ENABLE(); __HAL_RCC_GPIOC_CLK_ENABLE(); \
                                 __HAL_RCC_GPIOD_CLK_ENABLE(); __HAL_RCC_GPIOE_CLK_ENABLE(); } while (0)

#endif /* BOARD_H */
