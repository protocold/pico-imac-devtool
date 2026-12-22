#!/usr/bin/env python3
"""Explicitly release or re-arm the SPI bus on the Pico serprog CDC port."""
import argparse
import sys

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("port", help="serprog CDC0 device (e.g. /dev/ttyACM0 or COM5)")
    p.add_argument("command", choices=("float", "unfloat"))
    args = p.parse_args()
    try:
        import serial
    except ImportError:
        p.error("install pyserial with: python -m pip install pyserial")
    try:
        with serial.Serial(args.port, 115200, timeout=2, write_timeout=2,
                           exclusive=True if sys.platform.startswith("linux") else None) as port:
            port.reset_input_buffer()
            port.write(bytes([0x40 if args.command == "float" else 0x41]))
            port.flush()
            ack = port.read(1)
            if ack != b"\x06":
                print(f"No ACK (0x06); received {ack.hex() or 'timeout'}", file=sys.stderr)
                return 1
            print("SPI floated (GP12–GP15 high-Z)" if args.command == "float"
                  else "SPI re-armed (GP12–GP15)")
            return 0
    except (serial.SerialException, OSError) as exc:
        print(f"Serial error: {exc}", file=sys.stderr)
        return 1

if __name__ == "__main__":
    sys.exit(main())
