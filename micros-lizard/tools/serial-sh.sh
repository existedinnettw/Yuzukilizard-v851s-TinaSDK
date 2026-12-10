#!/usr/bin/env bash
# Run one command on the board's serial console and print what comes back.
# usage: serial-sh.sh "cmd" [seconds to listen, default 3]   (PORT=/dev/ttyACM0)
P=${PORT:-/dev/ttyACM0}
out=$(mktemp)
stty -F "$P" 115200 raw -echo
timeout "${2:-3}" cat "$P" > "$out" &
sleep 0.2
printf '%s\r\n' "$1" > "$P"
wait
tr -d '\r' < "$out"; rm -f "$out"
