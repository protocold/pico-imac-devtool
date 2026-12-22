#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT HUP INT TERM
cc_bin="${CC:-cc}"
for test in test_spi_float test_power_control test_power_sense test_uart_rx_ring; do
    "$cc_bin" -std=gnu11 -O2 -Wall -Wextra -Werror -Itests/mock \
      "tests/$test.c" -o "$out/$test"
    "$out/$test"
done
