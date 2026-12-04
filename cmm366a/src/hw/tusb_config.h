#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

/* CFG_TUSB_MCU comes from the build (OPT_MCU_STM32F2). */
#define CFG_TUSB_OS              OPT_OS_NONE
#define CFG_TUSB_MEM_ALIGN       __attribute__((aligned(4)))

#define BOARD_TUD_RHPORT         0
#define CFG_TUD_ENABLED          1
#define CFG_TUD_MAX_SPEED        OPT_MODE_FULL_SPEED
#define CFG_TUD_ENDPOINT0_SIZE   64
#define CFG_TUD_VBUS_DETECT_HW   0   /* VBUS is not wired to a sense pin we know of */

#define CFG_TUD_CDC              1
#define CFG_TUD_CDC_RX_BUFSIZE   1024
#define CFG_TUD_CDC_TX_BUFSIZE   4096
#define CFG_TUD_CDC_EP_BUFSIZE   64

#endif
