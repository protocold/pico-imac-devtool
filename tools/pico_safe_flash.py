#!/usr/bin/env python3
"""Preflight GP11 before running flashrom/flashprog. One optional six-second
shutdown pulse; never retry a power action. Requires GP11 interlock firmware."""
import argparse
import json
import os
import subprocess
import sys
import time
import uuid
import serial


def request(port, action, ms=None):
    item = {"id": uuid.uuid4().hex[:16], "action": action}
    if ms is not None:
        item["ms"] = ms
    port.write(json.dumps(item).encode("ascii") + b"\n")
    port.flush()
    deadline = time.monotonic() + 10
    buf = bytearray()
    while time.monotonic() < deadline:
        buf.extend(port.read(256))
        if len(buf) > 4096:
            raise ValueError("unexpected serial output")
        while b"\n" in buf:
            line, _, rest = buf.partition(b"\n")
            buf = bytearray(rest)
            try:
                r = json.loads(line)
            except (ValueError, UnicodeError):
                continue
            if isinstance(r, dict) and r.get("id") == item["id"]:
                if r.get("ok") is not True:
                    raise RuntimeError(r.get("error", "controller rejected request"))
                return r
    raise TimeoutError(f"{action}: no matching response; no action will be retried")


def check_status(r):
    for key in ("spi_armed", "sense_high", "spi_safe", "interlock_tripped", "pressed"):
        if type(r.get(key)) is not bool:
            raise RuntimeError("controller does not expose GP11 interlock status")
    if r["spi_armed"]:
        raise RuntimeError("SPI is already armed; stop existing programmer, then float it manually")
    if r["interlock_tripped"]:
        raise RuntimeError("interlock tripped; stop existing programmer and inspect rail, then explicitly float SPI")
    if r["pressed"]:
        raise RuntimeError("another power pulse is active")
    return r


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--power-port", default=os.environ.get("BOARD_POWER_PORT"))
    p.add_argument("--spi-port", default=os.environ.get("BOARD_SPI_PORT"))
    p.add_argument("--spispeed", default="1M")
    p.add_argument("--tool", choices=("flashrom", "flashprog"), default="flashrom")
    p.add_argument("--shutdown-if-on", action="store_true",
                   help="authorize one 6000ms GP10 hold if GP11 reads high; verify wiring first")
    p.add_argument("flash_args", nargs=argparse.REMAINDER, help="arguments after --, e.g. -- -w rom.bin")
    a = p.parse_args()
    if not a.power_port or not a.spi_port:
        p.error("specify --power-port and --spi-port, or BOARD_POWER_PORT and BOARD_SPI_PORT")
    if os.path.realpath(a.power_port) == os.path.realpath(a.spi_port):
        p.error("power and SPI ports must be distinct")
    if any("," in v or ":" in v for v in (a.spi_port,a.spispeed)):
        p.error("invalid serprog device path or SPI speed")
    args = a.flash_args[1:] if a.flash_args[:1] == ["--"] else a.flash_args
    if any(x.startswith("-p") or x.startswith("--programmer") for x in args):
        p.error("programmer is selected by --spi-port; do not pass -p/--programmer")
    port = serial.Serial(port=None, baudrate=115200, timeout=0.2, write_timeout=2)
    port.dtr = port.rts = False
    if os.name != "nt":
        port.exclusive = True
    try:
        port.port = a.power_port
        port.open()
        time.sleep(0.3)
        port.reset_input_buffer()
        state = check_status(request(port, "status"))
        if state["sense_high"]:
            if not a.shutdown_if_on:
                raise RuntimeError("GP11 high: board on/asleep or wire disconnected; verify connection and authorize --shutdown-if-on")
            print("GP11 high: issuing one 6000 ms power-button pulse.", flush=True)
            request(port, "pulse", 6000)
        deadline = time.monotonic() + 10
        while True:
            state = check_status(request(port, "status"))
            if state["spi_safe"] and not state["sense_high"]:
                break
            if time.monotonic() >= deadline:
                raise RuntimeError("rail did not become safely low; refusing to start programmer")
            time.sleep(0.2)
        print("GP11 low for at least two seconds; launching programmer.", flush=True)
    except (serial.SerialException, OSError, ValueError, TimeoutError, RuntimeError) as exc:
        print(f"Preflight aborted: {exc}. No automatic action retries.", file=sys.stderr)
        return 1
    finally:
        port.close()
    cmd = [a.tool, "-p", f"serprog:dev={a.spi_port},spispeed={a.spispeed}", *args]
    try:
        return subprocess.call(cmd)
    except OSError as exc:
        print(f"Could not launch programmer: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
