/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Single producer (UART IRQ), single consumer (USB task), on one core.
 * Volatile accesses preserve publication order on the RP2040 Cortex-M0+.
 * Both indices are naturally aligned, unsigned 32-bit monotonic counters.
 */
#ifndef UART_RX_RING_H
#define UART_RX_RING_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#define UART_RX_RING_SIZE (32u * 1024u)
#define UART_RX_RING_MASK (UART_RX_RING_SIZE - 1u)
typedef struct {
    volatile uint32_t head, tail;
    volatile uint8_t data[UART_RX_RING_SIZE];
} uart_rx_ring_t;
static inline bool uart_rx_ring_push(uart_rx_ring_t *r, uint8_t v) {
    const uint32_t h = r->head;
    if (h - r->tail >= UART_RX_RING_SIZE) return false;
    r->data[h & UART_RX_RING_MASK] = v;
    r->head = h + 1u;
    return true;
}
/* Peek, then consume only the bytes USB accepted. Never wait in the producer. */
static inline size_t uart_rx_ring_peek(uart_rx_ring_t *r, uint8_t *out, size_t cap) {
    const uint32_t t = r->tail;
    uint32_t count = r->head - t;
    if (count > cap) count = (uint32_t)cap;
    for (uint32_t i = 0; i < count; ++i)
        out[i] = r->data[(t+i) & UART_RX_RING_MASK];
    return count;
}
static inline void uart_rx_ring_consume(uart_rx_ring_t *r, size_t n) {
    r->tail += (uint32_t)n;
}
#endif
