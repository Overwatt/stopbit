#include "console.h"
#include "board.h"

#ifdef BOARD_CONSOLE_UART
#include "cli.h"
#include "lineedit.h"
#include "lpuart.h"
#include "stm32h7xx_hal.h"
#include <stdio.h>
#include <string.h>

#define BAUD     115200u
#define RX_SZ    256u            /* powers of two */
#define TX_SZ    512u
#define QUIET_MS 30000u          /* silence after which Enter shows the banner again */
#define PROMPT   "stopbit> "
#define LE_MAX_STR "200"
_Static_assert(LE_MAX == 200, "the message names the limit");

/* Interrupt-driven rings (free-running indices): the ISR fills RX and drains TX, the main
 * loop does the reverse. The command's output waits in s_out and is fed to the TX ring as
 * room comes, so nothing is dropped and the main loop never waits for the line. */
static uint8_t s_rx[RX_SZ], s_tx[TX_SZ];
static volatile uint32_t s_rh, s_rt, s_th, s_tt, s_rx_lost;
static char s_out[CLI_OUT] __attribute__((section(".d2_bss")));   /* D2: DTCM is the stack's */

static lineedit_t s_le;
static const char *s_src;        /* what is being sent, or NULL when idle */
static size_t s_pos, s_len;
static char s_prev = '\n';       /* the last character sent */
static uint32_t s_last_rx;
static bool s_ok, s_started, s_then_prompt;   /* s_then_prompt: the prompt follows what is being sent */

void BOARD_CONSOLE_IRQ_HANDLER(void)
{
    USART_TypeDef *u = BOARD_CONSOLE_UART;
    if (u->ISR & (USART_ISR_PE | USART_ISR_FE | USART_ISR_NE | USART_ISR_ORE))
        u->ICR = USART_ICR_PECF | USART_ICR_FECF | USART_ICR_NECF | USART_ICR_ORECF;
    while (u->ISR & USART_ISR_RXNE_RXFNE) {
        uint8_t b = (uint8_t)u->RDR;
        if (s_rh - s_rt >= RX_SZ) { s_rx_lost++; continue; }
        s_rx[s_rh & (RX_SZ - 1)] = b;
        __DMB();
        s_rh++;
    }
    if (u->CR1 & USART_CR1_TXEIE_TXFNFIE) {
        while ((u->ISR & USART_ISR_TXE_TXFNF) && s_th != s_tt) {
            u->TDR = s_tx[s_tt & (TX_SZ - 1)];
            s_tt++;
        }
        if (s_th == s_tt) u->CR1 &= ~USART_CR1_TXEIE_TXFNFIE;
    }
}

static uint32_t tx_free(void) { return TX_SZ - (s_th - s_tt); }
static void tx_put(char c) { s_tx[s_th & (TX_SZ - 1)] = (uint8_t)c; __DMB(); s_th++; }

static void send_text(const char *s, size_t n, bool then_prompt)
{
    s_src = s; s_pos = 0; s_len = n; s_then_prompt = then_prompt;
}

static void send_prompt(void)
{
    static const char P[] = PROMPT, PN[] = "\n" PROMPT;
    if (s_prev == '\n') send_text(P, sizeof P - 1, false);
    else send_text(PN, sizeof PN - 1, false);
}

static void send_banner(void)
{
    cli_sys_t sys;
    cli_sys(&sys);
    bool none = !sys.ip[0] || !strcmp(sys.ip, "0.0.0.0");
    snprintf(s_out, sizeof s_out, "Stopbit %s on %s, %s; type help\n", sys.version, sys.host,
             none ? "no address yet" : sys.ip);
    send_text(s_out, strlen(s_out), true);
}

/* Moves what is being sent into the TX ring as far as it fits; LF goes out as CRLF. */
static void pump(void)
{
    while (s_src && s_pos < s_len && tx_free() >= 2) {
        char c = s_src[s_pos++];
        if (c == '\n' && s_prev != '\r') tx_put('\r');
        tx_put(c);
        s_prev = c;
    }
    if (s_src && s_pos >= s_len) {
        if (s_then_prompt) send_prompt();
        else s_src = NULL;
    }
    /* The ISR may have stopped just as the main loop added bytes: always make sure. */
    if (s_th != s_tt) BOARD_CONSOLE_UART->CR1 |= USART_CR1_TXEIE_TXFNFIE;
}

void console_init(void)
{
    USART_TypeDef *u = BOARD_CONSOLE_UART;
    GPIO_InitTypeDef g = { .Pin = BOARD_CONSOLE_TX_PIN | BOARD_CONSOLE_RX_PIN, .Mode = GPIO_MODE_AF_PP,
                           .Pull = GPIO_PULLUP, .Speed = GPIO_SPEED_FREQ_MEDIUM, .Alternate = BOARD_CONSOLE_AF };
    __HAL_RCC_GPIOB_CLK_ENABLE();
    BOARD_CONSOLE_CLK_EN();
    RCC->D3CCIPR &= ~RCC_D3CCIPR_LPUART1SEL;               /* kernel clock: APB4 (D3PCLK1) */
    uint32_t f = HAL_RCCEx_GetD3PCLK1Freq(), brr = lpuart_brr(f, BAUD);
    /* LPUART: BRR = 256 x f / baud (lpuart.h), valid from 0x300 to 0xFFFFF. */
    if (brr < LPUART_BRR_MIN || brr > LPUART_BRR_MAX) return;     /* no console, rather than a wrong rate */
    u->CR1 = 0;
    u->PRESC = 0;
    u->BRR = brr;
    u->CR2 = 0;
    u->CR3 = 0;
    u->ICR = 0xFFFFFFFFu;
    u->CR1 = USART_CR1_FIFOEN | USART_CR1_UE | USART_CR1_RE | USART_CR1_TE | USART_CR1_RXNEIE_RXFNEIE;
    HAL_GPIO_Init(BOARD_CONSOLE_PORT, &g);
    NVIC_SetPriority(BOARD_CONSOLE_IRQn, 6);
    NVIC_EnableIRQ(BOARD_CONSOLE_IRQn);
    s_out[0] = 0;
    s_ok = true;
    s_last_rx = HAL_GetTick();
}

/* Output is being sent: Ctrl-C in what has come in drops the rest of it. Other bytes wait in the
 * RX ring (256 bytes of type-ahead; the ISR drops what does not fit). */
static void check_abort(void)
{
    static const char CC[] = "^C\n";
    for (uint32_t i = s_rt; i != s_rh; i++)
        if (s_rx[i & (RX_SZ - 1)] == 0x03) {
            s_rt = i + 1;
            send_text(CC, sizeof CC - 1, true);
            return;
        }
}

void console_poll(void)
{
    if (!s_ok) return;
    if (!s_started) { s_started = true; send_banner(); }
    if (s_src) check_abort();
    pump();
    while (!s_src && s_rt != s_rh && tx_free() >= LE_ECHO) {
        uint8_t c = s_rx[s_rt & (RX_SZ - 1)];
        char e[LE_ECHO];
        size_t ne;
        uint32_t now = HAL_GetTick(), quiet = now - s_last_rx;
        s_rt++;
        s_last_rx = now;
        le_event_t ev = lineedit_feed(&s_le, c, e, &ne);
        for (size_t i = 0; i < ne; i++) { tx_put(e[i]); s_prev = e[i]; }
        if (ev == LE_LINE) {
            if (!s_le.buf[0] && quiet >= QUIET_MS) send_banner();
            else if (!s_le.buf[0]) send_prompt();
            else { cli_run(s_le.buf, s_out, sizeof s_out); send_text(s_out, strlen(s_out), true); }
        } else if (ev == LE_CANCEL) {
            send_prompt();
        } else if (ev == LE_TOOLONG) {
            static const char M[] = "line too long (at most " LE_MAX_STR " characters)\n";
            send_text(M, sizeof M - 1, true);
        }
        pump();
    }
    pump();
}

#endif
