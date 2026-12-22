#!/usr/bin/env python3
"""Control the Pico GP10 active-low power button via the third USB CDC port. No automatic action retries."""
import argparse
import json
import os
import sys
import time
import uuid
import serial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("status", "press", "hold", "release", "pulse"))
    parser.add_argument("--port", default=os.environ.get("BOARD_POWER_PORT"))
    parser.add_argument("--ms", type=int)
    args = parser.parse_args()
    if not args.port:
        parser.error("specify --port or BOARD_POWER_PORT; never auto-select a serial device")
    if args.action == "pulse" and (args.ms is None or not 100 <= args.ms <= 6000):
        parser.error("pulse requires --ms 100..6000")
    if args.action != "pulse" and args.ms is not None:
        parser.error("--ms applies only to pulse")
    request = {"id": uuid.uuid4().hex[:16], "action": args.action}
    if args.action == "pulse":
        request["ms"] = args.ms
    connection = serial.Serial(port=None, baudrate=115200, timeout=0.2, write_timeout=2)
    # Set these BEFORE opening: the Pico power service does not require DTR/RTS.
    connection.dtr = False
    connection.rts = False
    if os.name != "nt":
        connection.exclusive = True
    try:
        connection.port = args.port
        connection.open()
        # Allow the USB serial connection to settle before sending.
        time.sleep(2)
        connection.reset_input_buffer()
        # No leading newline: never complete a potentially stale partial command.
        connection.write(json.dumps(request).encode("ascii") + b"\n")
        connection.flush()
        deadline = time.monotonic() + 10
        buffer = bytearray()
        while time.monotonic() < deadline:
            data = connection.read(256)
            if not data:
                continue
            buffer.extend(data)
            if len(buffer) > 4096:
                raise ValueError("unexpected serial output; refusing to continue")
            while b"\n" in buffer:
                raw, _, rest = buffer.partition(b"\n")
                buffer = bytearray(rest)
                try:
                    reply = json.loads(raw.decode("utf-8"))
                except (ValueError, UnicodeError):
                    continue
                if isinstance(reply, dict) and reply.get("id") == request["id"]:
                    print(json.dumps(reply, indent=2))
                    return 0 if reply.get("ok") else 1
        raise TimeoutError("no matching reply within 10 seconds")
    except (serial.SerialException, OSError, ValueError, TimeoutError) as exc:
        print(f"{exc}. NOT retried; action may already have occurred.", file=sys.stderr)
        return 1
    finally:
        connection.close()


if __name__ == "__main__":
    sys.exit(main())
