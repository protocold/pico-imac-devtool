#pragma once
#include "pico/stdlib.h"
void tud_task(void);
bool tud_mounted(void);
bool tud_cdc_n_ready(uint8_t);
uint32_t tud_cdc_n_available(uint8_t);
uint32_t tud_cdc_n_read(uint8_t, void*, uint32_t);
uint32_t tud_cdc_n_write_available(uint8_t);
uint32_t tud_cdc_n_write(uint8_t, const void*, uint32_t);
void tud_cdc_n_read_flush(uint8_t);
void tud_cdc_n_write_clear(uint8_t);
void tud_cdc_n_write_flush(uint8_t);
void tusb_init(void);
