/* uart.c — see uart.h. */
#include "uart.h"
#include "board.h"
#include "stm32f2xx.h"
#include "ramfunc.h"

typedef struct {
    volatile uint16_t head, tail;     /* head: written by the producer, tail: by the consumer */
    uint16_t size;                    /* a power of two */
    uint8_t *buf;
} ring_t;

static inline __attribute__((always_inline)) size_t ring_used(const ring_t *r) { return (uint16_t)(r->head - r->tail) & (r->size - 1); }
static inline __attribute__((always_inline)) size_t ring_free(const ring_t *r) { return r->size - 1 - ring_used(r); }

/* buf isn't volatile, so the compiler could move its accesses across the volatile index ones;
 * a compiler barrier keeps each data access on its side of the index update (one core, in
 * order: no hardware barrier needed). */
#define BARRIER() __asm volatile("" ::: "memory")

RAMFUNC static size_t ring_get(ring_t *r, uint8_t *d, size_t max) {
    size_t n = 0;
    while (n < max && r->tail != r->head) {
        BARRIER();                                   /* the data only after head showed it */
        d[n++] = r->buf[r->tail];
        BARRIER();                                   /* ... and read before tail frees it */
        r->tail = (uint16_t)((r->tail + 1) & (r->size - 1));
    }
    return n;
}

RAMFUNC static void ring_put_all(ring_t *r, const uint8_t *d, size_t n) {   /* caller checked room */
    for (size_t i = 0; i < n; i++) {
        r->buf[r->head] = d[i];
        BARRIER();                                   /* the data stored before head shows it */
        r->head = (uint16_t)((r->head + 1) & (r->size - 1));
    }
}

static uint32_t brr(uint32_t pclk, uint32_t baud) { return (pclk + baud / 2) / baud; }

static void pin_af(GPIO_TypeDef *g, int pin, uint32_t af, bool pullup) {
    g->AFR[pin >> 3] = (g->AFR[pin >> 3] & ~(0xFu << (4 * (pin & 7)))) | (af << (4 * (pin & 7)));
    g->PUPDR = (g->PUPDR & ~(3u << (2 * pin))) | ((pullup ? 1u : 0u) << (2 * pin));
    g->OSPEEDR = (g->OSPEEDR & ~(3u << (2 * pin))) | (1u << (2 * pin));
    g->MODER = (g->MODER & ~(3u << (2 * pin))) | (2u << (2 * pin));
}

/* ------------------------------------------------------- USART2: module -- */

/* The handlers and the ring code run from RAM (ramfunc.h), so bytes keep arriving while flash
 * is erased. */

static uint8_t mrx_buf[2048], mtx_buf[2048];
static ring_t mrx = {0, 0, sizeof mrx_buf, mrx_buf}, mtx = {0, 0, sizeof mtx_buf, mtx_buf};
static volatile uint32_t m_errors;

RAMFUNC void USART2_IRQHandler(void) {
    uint32_t sr = USART2->SR;
    if (sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        uint8_t c = (uint8_t)USART2->DR;               /* reading DR after SR clears the errors */
        if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE)) m_errors++;
        if (sr & USART_SR_RXNE) {
            if (ring_free(&mrx)) ring_put_all(&mrx, &c, 1);
            else m_errors++;
        }
    }
    if ((USART2->CR1 & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
        uint8_t c;
        if (ring_get(&mtx, &c, 1)) USART2->DR = c;
        else USART2->CR1 &= ~USART_CR1_TXEIE;
    }
}

void mod_uart_init(uint32_t baud) {
    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
    (void)RCC->APB1ENR;
    USART2->CR1 = 0;
    USART2->CR2 = 0;
    USART2->CR3 = 0;
    USART2->BRR = brr(BOARD_PCLK1, baud);
    pin_af(GPIOA, 2, 7, false);
    pin_af(GPIOA, 3, 7, true);
    mrx.head = mrx.tail = 0;
    mtx.head = mtx.tail = 0;
    USART2->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
    NVIC_SetPriority(USART2_IRQn, 1);
    NVIC_EnableIRQ(USART2_IRQn);
}

void mod_uart_baud(uint32_t baud) {
    uint32_t t0 = board_ms();
    while ((ring_used(&mtx) || !(USART2->SR & USART_SR_TC)) && board_ms() - t0 < 100) {}
    USART2->CR1 &= ~USART_CR1_UE;
    USART2->BRR = brr(BOARD_PCLK1, baud);
    USART2->CR1 |= USART_CR1_UE;
}

size_t mod_uart_read(uint8_t *d, size_t max) { return ring_get(&mrx, d, max); }
size_t mod_uart_room(void) { return ring_free(&mtx); }
uint32_t mod_uart_errors(void) { return m_errors; }

size_t mod_uart_write(const uint8_t *d, size_t n) {
    if (n == 0 || ring_free(&mtx) < n) return 0;
    ring_put_all(&mtx, d, n);
    USART2->CR1 |= USART_CR1_TXEIE;
    return n;
}

/* ----------------------------- the controller's line: USART6 (RS485) or USART3 (RS232) -- */

static uint8_t lrx_buf[1024], ltx_buf[512];
static ring_t lrx = {0, 0, sizeof lrx_buf, lrx_buf}, ltx = {0, 0, sizeof ltx_buf, ltx_buf};
static volatile uint32_t l_errors, l_last_us, l_sent, l_heard;
static volatile bool l_sending;                /* from the first byte queued to TC after the
                                                  last (RS485: PB12 low meanwhile) */
static USART_TypeDef *volatile l_u;            /* the USART in use; NULL before line_init */
static IRQn_Type l_irq;
static int l_port;

RAMFUNC static void line_irq(USART_TypeDef *u) {
    uint32_t sr = u->SR;
    if (u != l_u) { u->CR1 = 0; return; }      /* the port not in use: silence it */
    if (sr & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) {
        uint8_t c = (uint8_t)u->DR;            /* with parity, bit 8 is the parity bit */
        l_last_us = TIM2->CNT;               /* board_us(), read here: this runs from RAM */
        if (sr & (USART_SR_ORE | USART_SR_FE | USART_SR_NE | USART_SR_PE)) l_errors++;
        else if (sr & USART_SR_RXNE) {
            l_heard++;
            if (ring_free(&lrx)) ring_put_all(&lrx, &c, 1);
            else l_errors++;
        }
    }
    if ((u->CR1 & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
        uint8_t c;
        if (ring_get(&ltx, &c, 1)) {
            u->DR = c;
            l_sent++;
        } else {
            u->CR1 &= ~USART_CR1_TXEIE;
            u->CR1 |= USART_CR1_TCIE;          /* release the line after the stop bit */
        }
    }
    if ((u->CR1 & USART_CR1_TCIE) && (sr & USART_SR_TC)) {
        u->CR1 &= ~USART_CR1_TCIE;
        GPIOB->BSRR = 1u << 12;              /* PB12 high, receive: board_rs485_transmit(false), from RAM */
        l_sending = false;
        l_last_us = TIM2->CNT;               /* board_us(), read here: this runs from RAM */
    }
}
RAMFUNC void USART6_IRQHandler(void) { line_irq(USART6); }
RAMFUNC void USART3_IRQHandler(void) { line_irq(USART3); }

/* A USART pin given back: an input with its pull-up (a UART line's idle level); the pull is set
 * first, so the pin never floats. */
static void pin_in(GPIO_TypeDef *g, int pin) {
    g->PUPDR = (g->PUPDR & ~(3u << (2 * pin))) | (1u << (2 * pin));
    g->MODER &= ~(3u << (2 * pin));
}

void line_init(int port, uint32_t baud, int format) {
    board_rs485_transmit(false);               /* RS485 in receive first, whichever port: the bus is
                                                  never driven during a switch */
    bool rs232 = port == LINE_RS232;
    USART_TypeDef *u = rs232 ? USART3 : USART6;
    if (l_u && l_u != u) {                     /* the other port: off, its pins given back */
        NVIC_DisableIRQ(l_irq);
        l_u->CR1 = 0;
        if (l_u == USART3) { pin_in(GPIOB, 10); pin_in(GPIOB, 11); }
        else { pin_in(GPIOC, 6); pin_in(GPIOC, 7); }
        l_u = NULL;
    }
    if (rs232) { RCC->APB1ENR |= RCC_APB1ENR_USART3EN; (void)RCC->APB1ENR; }
    else { RCC->APB2ENR |= RCC_APB2ENR_USART6EN; (void)RCC->APB2ENR; }
    l_irq = rs232 ? USART3_IRQn : USART6_IRQn;
    NVIC_DisableIRQ(l_irq);
    u->CR1 = 0;
    l_sending = false;
    u->CR2 = format == 3 ? USART_CR2_STOP_1 : 0;                        /* 8N2: two stop bits */
    u->CR3 = 0;
    u->BRR = brr(rs232 ? BOARD_PCLK1 : BOARD_PCLK2, baud);              /* USART3 is on APB1 */
    if (rs232) { pin_af(GPIOB, 10, 7, false); pin_af(GPIOB, 11, 7, true); }
    else { pin_af(GPIOC, 6, 8, false); pin_af(GPIOC, 7, 8, true); }
    lrx.head = lrx.tail = 0;
    ltx.head = ltx.tail = 0;
    uint32_t cr1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
    if (format == 1 || format == 2) cr1 |= USART_CR1_M | USART_CR1_PCE;   /* 8 data + parity */
    if (format == 2) cr1 |= USART_CR1_PS;                                  /* odd */
    l_port = rs232 ? LINE_RS232 : LINE_RS485;
    l_u = u;
    u->CR1 = cr1;
    l_last_us = board_us();
    NVIC_SetPriority(l_irq, 1);
    NVIC_EnableIRQ(l_irq);
}

size_t line_read(uint8_t *d, size_t max) { return ring_get(&lrx, d, max); }
uint32_t line_errors(void) { return l_errors; }
int line_port(void) { return l_port; }
void line_counts(uint32_t *sent, uint32_t *heard) { *sent = l_sent; *heard = l_heard; }
bool line_tx_idle(void) { return !l_sending && ring_used(&ltx) == 0; }
uint32_t line_quiet_us(void) {
    if (l_sending) return 0;
    uint32_t last = l_last_us;     /* read before the clock: a byte arriving between the two reads
                                      must not make the difference wrap to ~4e9 (a false silence) */
    return board_us() - last;
}

size_t line_write(const uint8_t *d, size_t n) {
    USART_TypeDef *u = l_u;
    if (!u || n == 0 || ring_free(&ltx) < n) return 0;
    NVIC_DisableIRQ(l_irq);
    ring_put_all(&ltx, d, n);
    if (!l_sending) {
        l_sending = true;
        if (l_port == LINE_RS485) board_rs485_transmit(true);
    }
    u->CR1 &= ~USART_CR1_TCIE;
    u->CR1 |= USART_CR1_TXEIE;
    NVIC_EnableIRQ(l_irq);
    return n;
}
