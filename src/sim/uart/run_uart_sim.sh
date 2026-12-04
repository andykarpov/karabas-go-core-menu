#!/bin/sh
# tb_uart_fast (ghdl): the uarts of esp8266.vhd at 115200 and 921600.
set -e
cd "$(dirname "$0")"
W=$(mktemp -d)
ghdl -a --workdir="$W" ../../rtl/uart/uart_tx.vhd ../../rtl/uart/uart_rx.vhd tb_uart_fast.vhd
ghdl -e --workdir="$W" tb_uart_fast
ghdl -r --workdir="$W" tb_uart_fast 2>&1 | sed 's/.*(report note): //'
rm -f tb_uart_fast e~tb_uart_fast.o
rm -rf "$W"
