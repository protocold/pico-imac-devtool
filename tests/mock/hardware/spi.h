#pragma once
#include "pico/stdlib.h"
typedef struct { int placeholder; } spi_inst_t;
extern spi_inst_t *spi1;
uint spi_init(spi_inst_t*, uint);
void spi_deinit(spi_inst_t*);
uint spi_set_baudrate(spi_inst_t*, uint);
int spi_write_blocking(spi_inst_t*, const uint8_t*, uint32_t);
int spi_read_blocking(spi_inst_t*, uint8_t, uint8_t*, uint32_t);
