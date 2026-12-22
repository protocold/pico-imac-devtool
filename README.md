# Pico iMac DevTool

## TL;DR

One Raspberry Pi Pico (RP2040), one USB connection to your development PC,
three tools for iMac firmware development:

- **SPI flash programmer** — compatible with flashrom and flashprog, with
  explicit bus release so the programmer can stay connected while booting.
- **Serial console** — RX-only UART for capturing debug output at 115200
  baud (8N1).
- **Remote power control** — emulates the iMac's power button, with a
  power-state interlock and optional automatic shutdown before flashing.

It replaces the CH341A, PL2303 and ESP32 in my original setup. The FT232H
is still needed for EHCI USB debug when using that debugging method.

[Download UF2](firmware/pico-imac-devtool-rp2040.uf2) ·
[Wiring](#pico-wiring) · [Installation](#install-the-firmware) ·
[Usage](#usage) · [Build from source](#build-from-source) ·
[Support my work](#support-my-work)

## Background: Ivy Bridge on the 2011 iMac

This project grew out of my firmware-hacking experiments on the 27-inch
2011 iMac (iMac12,2, Apple logic board 820-2828). My original goal was to
get Ivy Bridge processors working on a machine originally designed for
Sandy Bridge.

Firmware development involves a lot of repetition: modify the firmware,
flash it, boot the board, capture debug output, and start over. I probably
went through that cycle around 500 times — and no, I'm not kidding.

Of course, I didn't do all of that by hand. I developed an AI-assisted
automation pipeline to drive the firmware development and testing cycle.
Being able to program the flash, control the board's power and capture
debug output programmatically was central to making those iterations
practical.

Along the way, I tried various combinations of hardware to support that pipeline:

| Device | Role in my original setup |
|---|---|
| CH341A | Reading and writing the SPI flash |
| FT232H | High-speed EHCI USB debug dongle |
| PL2303 | USB-to-UART adapter to capture debug output |
| ESP32 | Remotely pressing the iMac's power button |

This worked, but it meant several USB devices, cables, and scripts on
the workbench. I wanted to simplify the setup and reduce the risk of
accidentally programming the SPI flash while the iMac was still running.

The result is Pico iMac DevTool: a single inexpensive Raspberry Pi Pico
that handles SPI programming, serial reception and power-button control
over three independent USB serial interfaces. It also monitors the
motherboard's power state to help prevent unintended SPI access while
the board is powered on. The FT232H can remain connected for early
coreboot debugging, with its compatible TTL serial output fed directly
into the Pico instead of the PL2303.

## Features

- Standard serprog over USB, usable by flashrom or flashprog.
- SPI1 on GP12–GP15, leaving the original SPI GPIOs unused.
- Explicit SPI float/unfloat commands to release the target's SPI bus
  without removing signal leads.
- Independent UART1 receive monitor on GP9, default 115200 8N1.
- Active-low, open-drain-style power-button emulation on GP10.
- A GP11 interlock with two seconds of stable-low qualification, plus an
  optional one-shot six-second power-button hold before flashing.
- Three independent USB CDC ACM interfaces.

This project extends the Libreboot-distributed
[pico-serprog](https://codeberg.org/Riku_V/pico-serprog) firmware.
It is an independent hobby project, not an official Libreboot, Apple,
Raspberry Pi or coreboot product.

## Hardware and electrical precautions

Use an original Raspberry Pi Pico (RP2040, 3.3 V GPIO). Use a common ground
and **confirm signal voltage, chip pinout, and target power sequencing**
before connecting anything. The Pico does not tolerate arbitrary 5 V or
12 V signals; a series resistor alone is not a level shifter. Use
appropriate isolation or a level-shifting interface when needed.

### Pico wiring

GPIO numbers are not physical header pin numbers.

| Function | GPIO | Pico physical pin |
|---|---|---:|
| UART RX (3.3 V TTL from target TX / debug dongle) | GP9 | 12 |
| Common ground | GND | 13 or 18 |
| Active-low power button | GP10 | 14 |
| Switched power sense (required, active high = unsafe) | GP11 | 15 |
| SPI MISO | GP12 | 16 |
| SPI CS# | GP13 | 17 |
| SPI SCK | GP14 | 19 |
| SPI MOSI | GP15 | 20 |

Standard **3.3 V SOIC-8 SPI NOR** reference (check the exact chip):

| Flash pin | Signal | Pico |
|---:|---|---|
| 1 | CS# | GP13, header 17 |
| 2 | MISO / DO | GP12, header 16 |
| 3 | WP# | Appropriate 3.3 V pull-up |
| 4 | GND | Header 18 |
| 5 | MOSI / DI | GP15, header 20 |
| 6 | SCK | GP14, header 19 |
| 7 | HOLD# / RESET# | Appropriate 3.3 V pull-up |
| 8 | VCC | Appropriate flash supply |

For an in-circuit flash, the motherboard can already supply the SPI
chip's VCC and pull-ups. **Do not tie two independent 3.3 V supplies
together** or add Pico VCC to an already powered target. Verify the
target's required standby state and ensure its SPI master is inactive.
Floating GP12–GP15 does not disconnect supply, ground, WP#/HOLD# or
protection diodes, and is not galvanic isolation.

### GP10: remote power button

Connect GP10 to a verified compatible active-low power-button signal, not
a power rail. Prefer an appropriate external open-drain transistor or
isolating interface if the target levels or current drive are uncertain.
The firmware never drives GP10 high: it either sinks the signal or
releases the pin as a high-impedance input. Keep the Pico powered when
directly attached to a powered target.

### GP11: power-state interlock

The firmware shipped here uses **active-high unsafe** sensing. On
the 820-2828, the intended candidate is the 3.3 V switched rail
`PP3V3_S3` (e.g. R502 pin 1, C3518 pin 1 or C3618 pin 1; independently
verify your board revision and actual measurements). It should be
approximately 3.3 V in the relevant powered states and approximately
0 V after shutdown with standby power present.

```text
Target PP3V3_S3 ---- 4.7 kΩ ---- GP11 (Pico header pin 15)
Target GND --------------------- GND  (Pico header pin 13 or 18)
```

A 1 kΩ series resistor is another reasonable option for a compatible
3.3 V signal; 100 Ω provides much less protection against misconfigured
outputs or contention. GP11 has an internal pull-up so a disconnected
sense lead ordinarily inhibits SPI. Confirm this behavior before testing.

**Do not connect GP11 to CORE_VOLTAGES_ON (LED502 pin 2 / Q502 drain) with
this firmware.** That node is an LED sink driven by system power-good,
not a switched supply rail. Its released/high state can also appear
during an incomplete power-up or failed POST, so merely inverting the
logic would not establish a reliable shutdown interlock. R502 pin 1 is
the candidate switched rail, not R502 pin 2 or LED502 pin 2.

The interlock is a software risk-reduction measure, not proof that the
PCH cannot drive SPI or that every circuit is unpowered. A short to
ground or the wrong sense node can defeat it. Do not deliberately bypass
it on an attached motherboard. For a disconnected, loose-chip bench
setup only, provide a known safe low level on GP11 (or use a separate
non-interlocked programmer).

## Install the firmware

A previously compiled RP2040 UF2 is in [firmware/](firmware/).
Start with the target **disconnected**.

1. Hold BOOTSEL on the Pico while connecting USB to the development PC.
2. Copy `firmware/pico-imac-devtool-rp2040.uf2` onto the RPI-RP2 drive.
3. Confirm that three CDC ACM ports enumerate.
4. Validate GP10 and GP11 with a meter and compatible test signals before
   connecting the target. Once attached, verify the interlock with the
   target off and on; begin with a read-only probe, not a write.

| USB CDC | Interface | Linux example | Purpose |
|---|---|---|---|
| CDC0 | if00 | /dev/ttyACM0 | SPI programmer |
| CDC1 | if02 | /dev/ttyACM1 | UART RX monitor |
| CDC2 | if04 | /dev/ttyACM2 | Power control / interlock status |

Device numbers and Windows COM numbers vary. On Linux identify the
actual interfaces using `ls -l /dev/serial/by-id/`; prefer the
persistent paths in automation. The USB VID:PID used by this
experimental firmware is `CAFE:4003`.

## Usage

Install PySerial for the optional host helpers:

```sh
python3 -m pip install pyserial
```

The examples below assume the Linux ports listed above, but replace the
paths with those belonging to your Pico.

### Read-only SPI probe and backup

```sh
flashrom -p serprog:dev=/dev/ttyACM0,spispeed=100k
flashrom -p serprog:dev=/dev/ttyACM0,spispeed=1M -r backup.bin
```

The equivalent flashprog programmer syntax is also supported. Begin at
a low speed and compare repeated reads before considering erase or write.
Higher SPI clock requests are subject to hardware divisors, the flash
datasheet, and signal integrity.

### Release or re-arm the SPI bus explicitly

```sh
python3 tools/picoctl.py /dev/ttyACM0 float
python3 tools/picoctl.py /dev/ttyACM0 unfloat
```

Never send these while another programming process is using the port, or
use float to deliberately interrupt an erase/write. The bus starts
released. Normal SPI access automatically attempts to re-arm the bus.
The interlock must permit any explicit or implicit re-arm.

### Receive the boot console

```sh
picocom -b 115200 --flow n /dev/ttyACM1
```

Set 115200 baud, 8 data bits, no parity, 1 stop bit, no flow control
and DTR asserted. No TX pin is configured; bytes sent to this USB
interface are discarded. The UART has an interrupt-fed 32 KiB receive
ring. If the terminal is not keeping up, data can be lost.
Supported alternate UART framing and baud choices follow CDC line coding.

### Power control and status

```sh
python3 tools/pico_powerctl.py status --port /dev/ttyACM2
python3 tools/pico_powerctl.py press --port /dev/ttyACM2
python3 tools/pico_powerctl.py hold --port /dev/ttyACM2
python3 tools/pico_powerctl.py pulse --ms 6000 --port /dev/ttyACM2
python3 tools/pico_powerctl.py release --port /dev/ttyACM2
```

| Command | Behavior |
|---|---|
| status | Read button and interlock status |
| press | 200 ms low, then release |
| hold | 5000 ms low, then release |
| pulse | Custom duration, 100–6000 ms |
| release | Cancel an active pulse and release GP10 |

A power pulse is rejected while SPI is armed. SPI is blocked during the
pulse and until GP11 has stayed low for two seconds afterwards. The
controller does not automatically retry power actions.

Status includes `sense_high`, `spi_safe` and `interlock_tripped`.
Status indicates the measured sense signal, not an independent
confirmation of every power rail.

### Optional guarded flashing

Verify the wiring, ensure no other process is using the programmer,
confirm you have a good backup, and use the wrapper to enforce preflight.

```sh
python3 tools/pico_safe_flash.py \
  --power-port /dev/ttyACM2 \
  --spi-port /dev/ttyACM0 \
  --shutdown-if-on --spispeed 1M -- -w bios.rom
```

With `--shutdown-if-on`, the wrapper requests one six-second hold if
GP11 reads high. It waits for the firmware to report that the rail is
low and qualified before launching flashrom. Without this option,
a high reading causes immediate refusal rather than changing target
power. A high reading can also indicate broken sensing wiring; verify
the connection first. A force shutdown is not guaranteed to turn an
already-off board off, which is why the sensed state is checked afterwards.

Use `--tool flashprog` for flashprog. The remaining arguments after
`--` are passed to the chosen tool. The underlying firmware guard
also applies when flashrom/flashprog are invoked directly.

## Build from source

The bundled image was compiled using Pico SDK 2.1.0 and ARM GNU
Toolchain 13.3.Rel1 (RP2040 release build). Install a suitable CMake,
native build tools and ARM embedded GCC. Use a compatible picotool
installation or allow the SDK to build it.

```sh
git clone --branch 2.1.0 --depth 1 https://github.com/raspberrypi/pico-sdk.git ../pico-sdk
git -C ../pico-sdk submodule update --init lib/tinyusb
export PICO_SDK_PATH="$(cd ../pico-sdk && pwd)"

# Run from this project's checkout
cmake -S . -B build -DPICO_BOARD=pico -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

The output is `build/pico_serprog.uf2`. Set PICO_SDK_PATH to the
absolute location of the SDK clone if using a different directory.

Run the host-side mock tests (no hardware needed):

```sh
sh tests/run_host_tests.sh
```

See [design and protocol notes](docs/DESIGN.md) for implementation
details and the test limitations.

## Project status and limitations

This is experimental firmware for bench use. The earlier SPI/UART variants
were used in the 820-2828 development workflow. The combined interlock
image was compiled and its UF2 structure and three CDC descriptors checked;
host-side mock tests cover GPIO state transitions, power timing, rail
qualification, SPI rejection/abort and UART buffering. Actual target
behavior, electrical interlock correctness and USB timing must still be
validated on your hardware before relying on the guard.

If the sense signal rises during programming, the firmware attempts to
abort and float SPI between serviced chunks. This is not an instantaneous
hardware disconnect. An interrupted erase or write may leave a damaged
firmware image. Maintain a verified recovery backup.

## Support my work

If Pico iMac DevTool saves you time or helps with your own firmware
experiments, consider buying me a coffee. Your support helps me keep
experimenting with old hardware and sharing the results.

**[☕ Buy me a coffee via PayPal](https://www.paypal.com/cgi-bin/webscr?cmd=_donations&business=hotdealforever%40gmail.com&item_name=Support+Pico+iMac+DevTool&currency_code=USD)**

You can also send support directly to my PayPal email:
`hotdealforever@gmail.com`. Contributions are entirely optional.

## Upstream and license

This work is based on Riku Viitanen's [pico-serprog](https://codeberg.org/Riku_V/pico-serprog)
as distributed by [Libreboot](https://libreboot.org/docs/install/spi.html#raspberry-pi-pico),
with earlier contributions from Mate Kukri, Thomas Roth
([stacksmashing/pico-serprog](https://github.com/stacksmashing/pico-serprog)),
and inspiration from [stm32-vserprog](https://github.com/dword1511/stm32-vserprog).
The upstream revision used for the initial build was
`3ea792664ed29ca1ff3e2e78d1d16099684781bd`.

The firmware is GPLv3 (see [COPYING](COPYING)); existing per-file
copyright and third-party license notices are retained. The new
project contains the modifications and documentation, not the
upstream authors' unmodified work alone. The TinyUSB-derived
configuration and descriptors preserve their MIT notices. The
obsolete upstream wiring image is not included here, because its
GPIO assignments differ from this project.
