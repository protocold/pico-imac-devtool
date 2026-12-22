/**
 * Copyright (C) 2021, Mate Kukri <km@mkukri.xyz>
 * Copyright (C) 2023, 2024, Riku Viitanen <riku.viitanen@protonmail.com>
 * Based on "pico-serprog" by Thomas Roth <code@stacksmashing.net>
 *
 * Licensed under GPLv3
 *
 * Also based on stm32-vserprog:
 *  https://github.com/dword1511/stm32-vserprog
 */

#define DESCRIPTION "SPI1 + UART GP9 + power GP10 + guard GP11"
#define WEBSITE "https://codeberg.org/Riku_V/pico-serprog/"

#include "pico/stdlib.h"
#include "pico/binary_info.h"
#include "hardware/spi.h"
#include "hardware/clocks.h"
#include "tusb.h"
#include "serprog.h"
#include "uart_monitor.h"
#include "power_control.h"
#include "power_sense.h"

#define CDC_ITF     0           /* USB CDC interface no */

#define SPI_IF      spi1        /* Which PL022 to use   */
#define SPI_CS_0    13		/* The default CS pin   */
#define SPI_MISO    12
#define SPI_MOSI    15
#define SPI_SCK     14

static bool spi_enabled;
static bool spi_ops_since_arm;
static bool usb_abort_pending;
static bool usb_mounted_seen;
static bool programmer_dtr;
uint cs_pin = SPI_CS_0;
#define NUM_CS_AVAILABLE 1	/* Number of usable chip selects */

static uint requested_baud = 12000000; /* Default request: 12 MHz */
static uint baud = 12000000; /* Actual clock returned by PL022 */

static const char progname[16] = "pico-serprog";

/* Map of supported serprog commands */
static const uint32_t cmdmap[8] = {
	[0] = (1 << S_CMD_NOP)         |
	(1 << S_CMD_Q_IFACE)     |
	(1 << S_CMD_Q_CMDMAP)    |
	(1 << S_CMD_Q_PGMNAME)   |
	(1 << S_CMD_Q_SERBUF)    |
	(1 << S_CMD_Q_BUSTYPE)   |
	(1 << S_CMD_SYNCNOP)     |
	(1 << S_CMD_O_SPIOP)     |
	(1 << S_CMD_S_BUSTYPE)   |
	(1 << S_CMD_S_SPI_FREQ)  |
	(1 << S_CMD_S_PIN_STATE) |
	(1 << S_CMD_S_SPI_CS),
	[2] = (1u << (S_CMD_SPI_FLOAT & 31)) |
	      (1u << (S_CMD_SPI_UNFLOAT & 31))
};


static void use_cs(uint pin) {
	gpio_put(pin, 1);
	gpio_set_dir(pin, GPIO_OUT);
	gpio_set_drive_strength(pin, GPIO_DRIVE_STRENGTH_12MA);
}

static void pullup_cs(uint pin) {
	gpio_set_dir(pin, GPIO_IN);
	gpio_pull_up(pin);
}

static bool enable_spi(void) {
	if (power_control_busy() || !power_sense_ready()) return false;
	if (spi_enabled) return true;
	/* Setup default CS as output, others as inputs with pull-ups */
	for (uint8_t i = SPI_CS_0+1; i<SPI_CS_0+NUM_CS_AVAILABLE; i++) {
	    gpio_init(i);
	    pullup_cs(i);
	}
	gpio_init(cs_pin);
	use_cs(cs_pin);

	/* Setup PL022 */
	baud = spi_init(SPI_IF, requested_baud);
	gpio_set_function(SPI_MISO, GPIO_FUNC_SPI);
	gpio_set_function(SPI_MOSI, GPIO_FUNC_SPI);
	gpio_set_function(SPI_SCK,  GPIO_FUNC_SPI);

	gpio_set_drive_strength(SPI_MISO, GPIO_DRIVE_STRENGTH_12MA);
	gpio_set_drive_strength(SPI_MOSI, GPIO_DRIVE_STRENGTH_12MA);
	gpio_set_drive_strength(SPI_SCK,  GPIO_DRIVE_STRENGTH_12MA);

	spi_enabled = 1;
	return true;
}

/* Release the GPIO before resetting PL022. GPIO init makes the SIO
 * direction input BEFORE changing the mux, so CS never pulses low. */
static void disable_pin(uint pin) {
    gpio_init(pin);
    gpio_disable_pulls(pin);
}

static void disable_spi(void) {
    for (uint8_t i = 0; i < NUM_CS_AVAILABLE; i++)
        disable_pin(SPI_CS_0 + i);
    disable_pin(SPI_MISO);
    disable_pin(SPI_MOSI);
    disable_pin(SPI_SCK);

    /* spi_deinit puts PL022 in reset. Do not access it again until init. */
    if (spi_enabled)
        spi_deinit(SPI_IF);
    spi_enabled = false;
    spi_ops_since_arm = false;
}

/* USB callbacks run in tud_task(), between SPI chunks, never in the
 * middle of a blocking PL022 transfer. Abort the old transaction before
 * any subsequent SPI access; reset only the programmer, not UART1. */
static void abort_usb_session(void) {
    disable_spi();
    usb_abort_pending = true;
}

void tud_umount_cb(void) {
    power_control_reset();
    abort_usb_session();
    usb_mounted_seen = false;
    programmer_dtr = false;
}

void tud_mount_cb(void) {
    /* Handle a reset + reconfiguration processed in one tud_task(). */
    if (usb_mounted_seen) {
        power_control_reset();
        abort_usb_session();
    }
    usb_mounted_seen = true;
    programmer_dtr = false;
}

void tud_suspend_cb(bool remote_wakeup_en) {
    (void)remote_wakeup_en;
    power_control_reset();
    abort_usb_session();
    programmer_dtr = false;
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts) {
    (void)rts;
    if (itf != CDC_ITF) return;
    /* A programming session which closes/aborts releases the bus. A
     * standalone 0x41 unfloat followed by picoctl closing the port is
     * deliberately persistent until float or a programming session ends. */
    if (programmer_dtr && !dtr && spi_ops_since_arm)
        abort_usb_session();
    programmer_dtr = dtr;
}

static inline void cs_select(uint cs_pin) {
	asm volatile("nop \n nop \n nop"); /* FIXME */
	gpio_put(cs_pin, 0);
	asm volatile("nop \n nop \n nop"); /* FIXME */
}

static inline void cs_deselect(uint cs_pin) {
	asm volatile("nop \n nop \n nop"); /* FIXME */
	gpio_put(cs_pin, 1);
	asm volatile("nop \n nop \n nop"); /* FIXME */
}

/* Keep both USB functions responsive even when flashrom is idle or stalled. */
static inline bool usb_service(void) {
    power_sense_service(power_control_busy());
    if (spi_enabled && !power_sense_ready()) {
        power_sense_trip();
        abort_usb_session();
    }
    tud_task();
    /* TinyUSB bus reset may clear the configuration without umount_cb. */
    if (usb_mounted_seen && !tud_mounted()) {
        power_control_reset();
        abort_usb_session();
        usb_mounted_seen = false;
        programmer_dtr = false;
    }
    uart_monitor_service();
    power_control_service(spi_enabled);
    power_sense_service(power_control_busy());
    if (spi_enabled && !power_sense_ready()) {
        power_sense_trip();
        abort_usb_session();
    }
    return !usb_abort_pending;
}

/* Bound the time spent inside blocking SPI operations to about 1ms at
 * low SPI clock rates. CS remains asserted across these chunks. */
static inline uint32_t spi_chunk_limit(void) {
    uint32_t n = baud / 8000u;
    return MAX(1u, MIN(n, 4096u));
}

static bool wait_for_read(void) {
    do {
        if (!usb_service()) return false;
    } while (!tud_cdc_n_available(CDC_ITF));
    return true;
}

static bool readbytes_blocking(void *buf, uint32_t len) {
    uint8_t *b = buf;
    while (len) {
        if (!wait_for_read()) return false;
        uint32_t r = tud_cdc_n_read(CDC_ITF, b, len);
        b += r;
        len -= r;
    }
    return true;
}

static bool readbyte_blocking(uint8_t *b) {
    return readbytes_blocking(b, 1);
}

static bool wait_for_write(void) {
    do {
        if (!usb_service()) return false;
    } while (!tud_cdc_n_write_available(CDC_ITF));
    return true;
}

static bool sendbytes_blocking(const void *buf, uint32_t len) {
    const uint8_t *b = buf;
    while (len) {
        if (!wait_for_write()) return false;
        uint32_t w = tud_cdc_n_write(CDC_ITF, b, len);
        b += w;
        len -= w;
    }
    return true;
}

static bool sendbyte_blocking(uint8_t b) {
    return sendbytes_blocking(&b, 1);
}

void s_cmd_s_bustype() {
	/* If SPI is among the requested bus types we succeed,
	 * fail otherwise */
	uint8_t bus;
	if (!readbyte_blocking(&bus)) return;
	if (bus & (1 << 3))
		sendbyte_blocking(S_ACK);
	else
		sendbyte_blocking(S_NAK);
}

void s_cmd_o_spiop() {
	static uint8_t buf[4096];
	uint32_t wlen = 0;
	uint32_t rlen = 0;
	if (!readbytes_blocking(&wlen, 3) || !readbytes_blocking(&rlen, 3)) return;

	/* A real SPI request is an implicit re-arm for normal serprog hosts.
     * Reject while a power pulse is active, draining the advertised write
     * payload without touching SPI so the serprog frame stays aligned. */
    if (!enable_spi()) {
        while (wlen) {
            uint32_t cur=MIN(wlen,sizeof(buf));
            if (!readbytes_blocking(buf,cur)) return;
            wlen-=cur;
        }
        sendbyte_blocking(S_NAK);
        return;
    }
	spi_ops_since_arm = true;
	cs_select(cs_pin);

	while (wlen) {
		uint32_t cur = MIN(wlen, spi_chunk_limit());
		if (!readbytes_blocking(buf, cur)) return;
		spi_write_blocking(SPI_IF, buf, cur);
		if (!usb_service()) return;
		wlen -= cur;
	}

	if (!sendbyte_blocking(S_ACK)) return;

	while (rlen) {
		uint32_t cur = MIN(rlen, spi_chunk_limit());
		spi_read_blocking(SPI_IF, 0, buf, cur);
		if (!usb_service() || !sendbytes_blocking(buf, cur)) return;
		rlen -= cur;
	}

	cs_deselect(cs_pin);
}

void s_cmd_s_spi_freq(void) {
    uint32_t want_baud;
    if (!readbytes_blocking(&want_baud, 4)) return;
    const uint32_t hz = clock_get_hz(clk_peri);
    /* PL022 divisors range from 2 to 254*256. Reject impossible rates,
     * including zero, instead of programming an invalid prescaler. */
    if (!want_baud || want_baud < (hz + 65023u) / 65024u ||
        want_baud > hz / 2u) {
        sendbyte_blocking(S_NAK);
        return;
    }
    requested_baud = want_baud;
    if (spi_enabled) {
        baud = spi_set_baudrate(SPI_IF, requested_baud);
    } else {
        /* PL022 is in reset while floated. Compute actual rate with
         * temporary internal init while all four GPIOs remain SIO inputs. */
        baud = spi_init(SPI_IF, requested_baud);
        spi_deinit(SPI_IF);
    }
    if (sendbyte_blocking(S_ACK))
        sendbytes_blocking(&baud, 4);
}

void s_cmd_s_pin_state(void) {
    uint8_t state;
    if (!readbyte_blocking(&state)) return;
    if (state) {
        if (!enable_spi()) { sendbyte_blocking(S_NAK); return; }
    } else {
        disable_spi();
        if (power_sense_tripped()) power_sense_clear_trip();
    }
    sendbyte_blocking(S_ACK);
}

void s_cmd_s_spi_cs() {
	uint8_t cs;
	if (!readbyte_blocking(&cs)) return;
	if (cs >= NUM_CS_AVAILABLE) {
		sendbyte_blocking(S_NAK);
		return;
	}

	cs += SPI_CS_0;
	if (spi_enabled) {
		if (cs_pin != cs) {
			pullup_cs(cs_pin);
			use_cs(cs);
		}
	}
	cs_pin = cs;
	sendbyte_blocking(S_ACK);
}


static void s_cmd_spi_float(void) {
    disable_spi();
    if (power_sense_tripped()) power_sense_clear_trip();
    sendbyte_blocking(S_ACK);
}

static void s_cmd_spi_unfloat(void) {
    if (!enable_spi()) { sendbyte_blocking(S_NAK); return; }
    /* Explicit manual arm survives closing picoctl without using SPI. */
    spi_ops_since_arm = false;
    sendbyte_blocking(S_ACK);
}

static void command_loop() {
	while (1) {
		if (usb_abort_pending) {
            usb_abort_pending = false;
            if (tud_cdc_n_ready(CDC_ITF)) {
                tud_cdc_n_read_flush(CDC_ITF);
                tud_cdc_n_write_clear(CDC_ITF);
            }
        }
        uint8_t cmd;
        if (!readbyte_blocking(&cmd)) continue;
#ifdef PICO_DEFAULT_LED_PIN
		gpio_put(PICO_DEFAULT_LED_PIN, 1);
#endif
		switch (cmd) {
		case S_CMD_NOP:
			sendbyte_blocking(S_ACK);
			break;
		case S_CMD_Q_IFACE:
			sendbyte_blocking(S_ACK);
			sendbyte_blocking(0x01);
			sendbyte_blocking(0x00);
			break;
		case S_CMD_Q_CMDMAP:
			sendbyte_blocking(S_ACK);
			sendbytes_blocking((uint8_t *)cmdmap, sizeof(cmdmap));
			break;
		case S_CMD_Q_PGMNAME:
			sendbyte_blocking(S_ACK);
			sendbytes_blocking(progname, sizeof(progname));
			break;
		case S_CMD_Q_SERBUF:
			sendbyte_blocking(S_ACK);
			sendbyte_blocking(0xFF);
			sendbyte_blocking(0xFF);
			break;
		case S_CMD_Q_BUSTYPE:
			sendbyte_blocking(S_ACK);
			sendbyte_blocking((1 << 3)); /* SPI */
			break;
		case S_CMD_SYNCNOP:
			sendbyte_blocking(S_NAK);
			sendbyte_blocking(S_ACK);
			break;
		case S_CMD_S_BUSTYPE:
			s_cmd_s_bustype();
			break;
		case S_CMD_O_SPIOP:
			s_cmd_o_spiop();
			break;
		case S_CMD_S_SPI_FREQ:
			s_cmd_s_spi_freq();
			break;
		case S_CMD_S_PIN_STATE:
			s_cmd_s_pin_state();
			break;
		case S_CMD_S_SPI_CS:
            s_cmd_s_spi_cs();
            break;
        case S_CMD_SPI_FLOAT:
            s_cmd_spi_float();
            break;
        case S_CMD_SPI_UNFLOAT:
            s_cmd_spi_unfloat();
            break;
		default:
			sendbyte_blocking(S_NAK);
		}

		tud_cdc_n_write_flush(CDC_ITF);

#ifdef PICO_DEFAULT_LED_PIN
		gpio_put(PICO_DEFAULT_LED_PIN, 0);
#endif
	}
}

int main() {
	/* Metadata for picotool */
	bi_decl(bi_program_description(DESCRIPTION));
	bi_decl(bi_program_url(WEBSITE));
#ifdef PICO_DEFAULT_LED_PIN
	bi_decl(bi_1pin_with_name(PICO_DEFAULT_LED_PIN, "Activity LED"));
#endif
	bi_decl(bi_1pin_with_name(SPI_MISO, "MISO"));
	bi_decl(bi_1pin_with_name(SPI_MOSI, "MOSI"));
	bi_decl(bi_1pin_with_name(SPI_SCK, "SCK"));
	bi_decl(bi_1pin_with_name(SPI_CS_0,   "CS_0 (default)"));
	bi_decl(bi_1pin_with_name(UART_MONITOR_RX_GPIO, "UART1 RX (monitor)"));
	bi_decl(bi_1pin_with_name(POWER_CONTROL_GPIO, "Power button active-low"));
	bi_decl(bi_1pin_with_name(POWER_SENSE_GPIO, "PP3V3_S3 power sense"));

	/* Release the power button before USB enumeration. */
	power_control_init();
	power_sense_init();
	/* Default to a released bus before USB enumeration. */
	disable_spi();
#ifdef PICO_DEFAULT_LED_PIN
	gpio_init(PICO_DEFAULT_LED_PIN);
	gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
#endif
	/* Start UART receiving before USB enumeration. */
	uart_monitor_init();
	/* Setup USB */
	tusb_init();
	/* SPI is re-armed explicitly or by a valid SPI operation. */

	command_loop();
	return 0;
}
