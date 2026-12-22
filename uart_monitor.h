/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef UART_MONITOR_H
#define UART_MONITOR_H
#define UART_MONITOR_CDC 1
#define UART_MONITOR_RX_GPIO 9
void uart_monitor_init(void);
void uart_monitor_service(void);
#endif
