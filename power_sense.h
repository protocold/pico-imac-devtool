/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef POWER_SENSE_H
#define POWER_SENSE_H
#include <stdbool.h>
#define POWER_SENSE_GPIO 11
#define POWER_SENSE_SETTLE_US 2000000u
void power_sense_init(void);
void power_sense_service(bool button_busy);
bool power_sense_high(void);
bool power_sense_ready(void);
void power_sense_trip(void);
void power_sense_clear_trip(void);
bool power_sense_tripped(void);
#endif
