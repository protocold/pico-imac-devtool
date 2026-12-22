# Design and protocol notes

## Architecture

```text
Development PC
   ├── CDC0 serprog   ── SPI1 GP12–15 ── SPI NOR
   ├── CDC1 UART RX   ←─ UART1 GP9  ←── target UART TX or FT232H TX
   └── CDC2 power/status ─ GP10 ────── active-low power button
                         ← GP11 ←──── switched 3.3 V sense
```

The RP2040's native USB device peripheral exposes three CDC ACM
functions. SPI, UART and power control use separate GPIOs. TinyUSB
is serviced between SPI chunks. UART reception uses a hardware
IRQ and single-producer/single-consumer 32 KiB ring buffer. At low
SPI clock speeds the chunk size scales with the requested clock
so USB servicing and guard checks are interleaved with long reads.

## SPI state machines

`main.c` retains the serprog command map and SPI transaction
handling from upstream, adapting the peripheral to SPI1.
Chip select 0 is GP13. The original unconditional CS-selection
return was corrected for the single supported chip select.

The following private command bytes are advertised in the command bitmap:

| Command | Response |
|---|---|
| 0x40 FLOAT | 0x06 ACK |
| 0x41 UNFLOAT | 0x06 ACK if permitted, 0x15 NAK otherwise |

No trailing arguments are required. `S_PIN_STATE` (0x15) with
a zero/nonzero byte also disables/enables SPI. Normal SPI operations
attempt to arm SPI when needed. Re-arming applies the requested
clock and sets CS high before selecting the output mode.

With SPI floated, all four pins are SIO inputs with internal pulls
disabled; SPI1 is deinitialized. Setting the SPI frequency while
floated does not mux the GPIOs back to SPI. USB suspend/reset/unmount
or a detectable programmer-session close following SPI operations
releases SPI, independent of the UART-only port.

The power guard is implemented in `power_sense.c`:
- GP11 is an input with a weak pull-up; high means unsafe.
- The signal must be continuously observed low for two seconds,
  with GP10 released, before SPI may arm.
- An active power pulse invalidates the low qualification.
- A high reading while SPI is armed aborts the session, floats
  the bus and latches a guard trip.
- Stop the programming process, inspect wiring and target, and
  issue explicit FLOAT to clear a trip; the low qualification
  starts again.

The polling guard is not a physical isolation switch, and the
interval between actual checks is not a hard real-time bound.
Partial writes can corrupt the target even if the guard trips.

## Power-control protocol

CDC2 accepts newline-delimited ASCII JSON. It is intentionally
independent of DTR/RTS because existing controller clients use
both signals deasserted. A valid request contains a 16-character
hex ID and one action, with duration in milliseconds only for
`pulse`.

```json
{"id":"0123456789abcdef","action":"pulse","ms":6000}
```

A response echoes the ID, with an `ok` flag, `pressed`,
`state` ("pressed" or "released"), `spi_armed`, `sense_high`,
`spi_safe`, `interlock_tripped` and `ms`. A failed response
also includes an `error` string. A timed pulse acknowledges
after the pin releases, not merely when asserted. This is
compatible with the original power-control client's ID matching.

The parser bounds input length, duration, and reply size.
Malformed or unknown fields are rejected. A hardware alarm
releases the button even if foreground USB servicing is
delayed; it never drives the pin high. USB reset/suspend/unmount
cancels the pending pulse and clears stale commands. The host
helpers do not repeat an action on timeout.

## UART monitor

`uart_monitor.c` initializes UART1 RX on GP9 at 115200 8N1.
TX is disabled and no pin is muxed as UART TX. Received data
is buffered in an interrupt-driven 32 KiB ring; the main
USB task drains the ring when CDC1 is ready and DTR asserted.
Supported changes of CDC line coding update UART speed/framing;
changes on CDC0/CDC2 do not reconfigure the UART. Overflow,
framing and other error conditions may lose bytes.

## Validation

`tests/run_host_tests.sh` compiles four host-only suites against
the mocked RP2040 and TinyUSB interfaces. The suites cover ring
wrap/overflow, SPI float/re-arm and abort, power-button request
validation and timer behavior, and guard qualification/trip.
They do not model analog levels, exact timing, the real SPI
chip or USB host drivers.

The included UF2 was saved from the previously compiled release
image, not reconstructed from this README. See
`firmware/SHA256SUMS` for its identity. No motherboard schematic,
boardview, ROM dump or private repair data is distributed.

For a hardware bring-up, validate the GPIO11 input with the target
disconnected, confirm high blocks SPI, then verify on the actual
target that the switched rail drops after shutdown and stays low.
Use read-only probes and compare repeated dumps before any write.
