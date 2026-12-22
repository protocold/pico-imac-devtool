/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef POWER_CONTROL_H
#define POWER_CONTROL_H
#include <stdbool.h>
#define POWER_CONTROL_GPIO 10
#define POWER_CONTROL_CDC 2
void power_control_init(void);
void power_control_reset(void);
bool power_control_busy(void);
void power_control_service(bool spi_armed);
#endif
