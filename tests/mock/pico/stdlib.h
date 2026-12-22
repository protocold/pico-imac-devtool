#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef unsigned int uint;
#define MAX(a,b) ((a)>(b)?(a):(b))
#define MIN(a,b) ((a)<(b)?(a):(b))
#define GPIO_IN 0
#define GPIO_OUT 1
#define GPIO_FUNC_SIO 5
#define GPIO_FUNC_SPI 1
#define GPIO_DRIVE_STRENGTH_12MA 3
#define PICO_DEFAULT_LED_PIN 25
void gpio_init(uint);
void gpio_put(uint, bool);
void gpio_set_dir(uint, bool);
void gpio_set_function(uint, uint);
void gpio_set_drive_strength(uint, uint);
void gpio_pull_up(uint);
void gpio_disable_pulls(uint);
typedef int32_t alarm_id_t;
typedef int64_t (*alarm_callback_t)(alarm_id_t, void*);
alarm_id_t add_alarm_in_ms(uint32_t, alarm_callback_t, void*, bool);
bool cancel_alarm(alarm_id_t);
uint64_t time_us_64(void);

bool gpio_get(uint);
