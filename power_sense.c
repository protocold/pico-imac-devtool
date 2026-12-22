/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "pico/stdlib.h"
#include "power_sense.h"
#include "power_control.h"

static bool low_seen;
static uint64_t low_since;
static bool tripped;

/* A disconnected wire reads high through the internal pull-up. */
void power_sense_init(void) {
    gpio_init(POWER_SENSE_GPIO);
    gpio_set_dir(POWER_SENSE_GPIO, GPIO_IN);
    gpio_pull_up(POWER_SENSE_GPIO);
    low_seen=false;
    tripped=false;
}

bool power_sense_high(void) { return gpio_get(POWER_SENSE_GPIO); }

void power_sense_service(bool button_busy) {
    if (button_busy || power_sense_high()) {
        low_seen=false;
    } else if (!low_seen) {
        low_seen=true;
        low_since=time_us_64();
    }
}

bool power_sense_tripped(void) { return tripped; }

bool power_sense_ready(void) {
    return !tripped && !power_control_busy() && !power_sense_high() &&
           low_seen && (time_us_64()-low_since>=POWER_SENSE_SETTLE_US);
}

void power_sense_trip(void) {
    tripped=true;
    low_seen=false;
}

void power_sense_clear_trip(void) {
    /* Requires explicit FLOAT / S_PIN_STATE=0 after an interrupted session. */
    tripped=false;
    low_seen=false;
}
