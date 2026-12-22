/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "pico/stdlib.h"
#include "hardware/uart.h"
#include "hardware/irq.h"
#include "tusb.h"
#include "uart_monitor.h"
#include "uart_rx_ring.h"

#define MON_UART uart1
#define MON_IRQ UART1_IRQ
#define MON_DEFAULT_BAUD 115200u

static uart_rx_ring_t ring;
static volatile uint32_t dropped_bytes;
static volatile uint32_t uart_error_words;
static uint32_t requested_baud = MON_DEFAULT_BAUD;
static uint8_t data_bits = 8, stop_bits = 1;
static uart_parity_t parity = UART_PARITY_NONE;

static void uart_monitor_irq(void) {
    while (uart_is_readable(MON_UART)) {
        const uint32_t word = uart_get_hw(MON_UART)->dr;
        if (word & (UART_UARTDR_OE_BITS | UART_UARTDR_FE_BITS |
                    UART_UARTDR_PE_BITS | UART_UARTDR_BE_BITS))
            ++uart_error_words;
        /* Overrun refers to a lost preceding byte; this byte is still valid
         * if it has no parity, framing or break error. */
        if (word & (UART_UARTDR_FE_BITS | UART_UARTDR_PE_BITS | UART_UARTDR_BE_BITS))
            continue;
        if (!uart_rx_ring_push(&ring, (uint8_t)word))
            ++dropped_bytes;  /* Keep earlier data if the USB host is slow. */
    }
}

void uart_monitor_init(void) {
    uart_init(MON_UART, MON_DEFAULT_BAUD);  /* 8N1, FIFO enabled */
    uart_set_hw_flow(MON_UART, false, false);
    /* RX-only: disable transmitter and do not mux any GPIO to UART TX. */
    hw_clear_bits(&uart_get_hw(MON_UART)->cr, UART_UARTCR_TXE_BITS);
    gpio_set_function(UART_MONITOR_RX_GPIO, GPIO_FUNC_UART);
    gpio_disable_pulls(UART_MONITOR_RX_GPIO);
    irq_set_exclusive_handler(MON_IRQ, uart_monitor_irq);
    irq_set_enabled(MON_IRQ, true);
    uart_set_irqs_enabled(MON_UART, true, false);
}

/* TinyUSB calls this in its foreground task, not in the UART interrupt.
 * Do not let baud changes on the flashrom CDC port reconfigure this UART.
 */
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *c) {
    if (itf != UART_MONITOR_CDC) return;
    if (c->bit_rate < 300u || c->bit_rate > 1000000u ||
        c->data_bits < 5 || c->data_bits > 8 ||
        (c->stop_bits != 0 && c->stop_bits != 2) || c->parity > 2)
        return;  /* Unsupported coding: retain the previous configuration. */
    const uint8_t nstop = c->stop_bits == 2 ? 2 : 1;
    const uart_parity_t npar = c->parity == 1 ? UART_PARITY_ODD :
                              c->parity == 2 ? UART_PARITY_EVEN : UART_PARITY_NONE;
    if (c->bit_rate == requested_baud && c->data_bits == data_bits &&
        nstop == stop_bits && npar == parity)
        return;  /* Preserve any boot data captured at the existing setting. */
    /* Stop UART IRQ delivery while the baud/format registers are updated. */
    irq_set_enabled(MON_IRQ, false);
    if (c->bit_rate != requested_baud)
        uart_set_baudrate(MON_UART, c->bit_rate);
    if (c->data_bits != data_bits || nstop != stop_bits || npar != parity)
        uart_set_format(MON_UART, c->data_bits, nstop, npar);
    requested_baud = c->bit_rate;
    data_bits = c->data_bits;
    stop_bits = nstop;
    parity = npar;
    /* Old-speed bytes are not mixed into the new-speed session. */
    ring.tail = ring.head;
    while (uart_is_readable(MON_UART)) (void)uart_get_hw(MON_UART)->dr;
    hw_clear_bits(&uart_get_hw(MON_UART)->cr, UART_UARTCR_TXE_BITS);
    irq_set_enabled(MON_IRQ, true);
}

/* Never wait for the UART terminal or call TinyUSB from the UART IRQ. */
void uart_monitor_service(void) {
    if (!tud_cdc_n_ready(UART_MONITOR_CDC)) return;
    /* Host-to-target writes are intentionally discarded: there is no TX. */
    if (tud_cdc_n_available(UART_MONITOR_CDC))
        tud_cdc_n_read_flush(UART_MONITOR_CDC);
    if (!tud_cdc_n_connected(UART_MONITOR_CDC)) return;
    uint8_t chunk[256];
    const uint32_t capacity = tud_cdc_n_write_available(UART_MONITOR_CDC);
    const size_t n = uart_rx_ring_peek(&ring, chunk, MIN(sizeof chunk, capacity));
    if (n) {
        const uint32_t written = tud_cdc_n_write(UART_MONITOR_CDC, chunk, n);
        uart_rx_ring_consume(&ring, written);
    }
    tud_cdc_n_write_flush(UART_MONITOR_CDC);
}
