/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../uart_rx_ring.h"
static uart_rx_ring_t ring;
int main(void) {
    uint8_t out[257];
    assert(uart_rx_ring_peek(&ring, out, sizeof out) == 0);
    /* Exact capacity, overflow drops newest, and all earlier bytes survive. */
    for (uint32_t i = 0; i < UART_RX_RING_SIZE; ++i)
        assert(uart_rx_ring_push(&ring, (uint8_t)i));
    assert(!uart_rx_ring_push(&ring, 0xff));
    /* Partial USB acceptance and wrap of the buffer address. */
    assert(uart_rx_ring_peek(&ring, out, 32) == 32);
    uart_rx_ring_consume(&ring, 13);
    for (unsigned i = 0; i < 13; ++i)
        assert(uart_rx_ring_push(&ring, (uint8_t)i));
    assert(!uart_rx_ring_push(&ring, 0xff));
    uint32_t expected = 13;
    while (expected < UART_RX_RING_SIZE + 13) {
        size_t n = uart_rx_ring_peek(&ring, out, sizeof out);
        assert(n > 0);
        for (size_t j = 0; j < n; ++j)
            assert(out[j] == (uint8_t)(expected+j));
        uart_rx_ring_consume(&ring, n);
        expected += n;
    }
    assert(uart_rx_ring_peek(&ring, out, sizeof out) == 0);
    /* Monotonic counter wrap near UINT32_MAX. */
    ring.head = ring.tail = UINT32_MAX - 5;
    for (int i = 0; i < 100; ++i)
        assert(uart_rx_ring_push(&ring, i));
    assert(uart_rx_ring_peek(&ring, out, 100) == 100);
    for (int i = 0; i < 100; ++i) assert(out[i] == i);
    uart_rx_ring_consume(&ring, 100);
    assert(ring.head == ring.tail);
    puts("PASS: UART ring empty, full, overflow, partial consume, byte order and uint32 wrap");
}
