#!/bin/sh
# Boots the kernel in QEMU without a display, types shell commands over the
# serial port, and checks the output. Exits non-zero on any failure.
set -u

KERNEL=${1:-build/kernel.elf}
QEMU=${QEMU:-qemu-system-i386}
QEMUFLAGS=${QEMUFLAGS:--m 3G}
OUT=$(mktemp)
trap 'rm -f "$OUT"' EXIT

# Wait for the kernel to set up COM1 before typing; it clears the UART FIFO on init.
# 'halt' powers QEMU off, so the run ends on its own; timeout is a safety net.
( sleep 3
  printf 'help\r'
  sleep 0.5
  printf 'echo hello from Qwerty OS\r'
  sleep 0.5
  printf 'mem\r'
  sleep 0.5
  printf 'uptime\r'
  sleep 0.5
  printf 'color 0015\r'
  sleep 0.5
  printf 'nosuchcommand\r'
  sleep 0.5
  printf 'halt\r'
  sleep 3
) | timeout 20 "$QEMU" -kernel "$KERNEL" $QEMUFLAGS -display none -serial stdio -no-reboot > "$OUT" 2>&1
status=$?

fail=0
check() {
    if grep -q -- "$1" "$OUT"; then
        echo "ok    $1"
    else
        echo "FAIL  $1"
        fail=1
    fi
}

check "Qwerty OS $(cat "$(dirname "$0")/../version.txt")"
check "GDT, IDT, PIC, timer, keyboard and mouse ready."
check "Graphics: 1024x768, 32-bit"
check "Type 'help' for a list of commands."
check "uptime  - time since boot"
check "^hello from Qwerty OS"
check "Upper memory:"
check "Usable RAM:   30[67][0-9] MiB"
check "0000000000100000 - [0-9a-f]\{16\}  usable"
check "^usage: color"
check "ticks)"
check "nosuchcommand: command not found"
check "Powering off."

if grep -q "KERNEL PANIC" "$OUT"; then
    echo "FAIL  kernel panicked"
    fail=1
fi
if [ "$status" -eq 124 ]; then
    echo "FAIL  QEMU did not power off (timed out)"
    fail=1
fi

# Second boot: the exception handler must catch a divide by zero.
PANIC_OUT=$(mktemp)
( sleep 3; printf 'crash\r'; sleep 2 ) \
    | timeout 8 "$QEMU" -kernel "$KERNEL" $QEMUFLAGS -display none -serial stdio -no-reboot > "$PANIC_OUT" 2>&1
if grep -q "KERNEL PANIC: Divide by zero (exception 0)" "$PANIC_OUT"; then
    echo "ok    crash -> divide-by-zero panic screen"
else
    echo "FAIL  crash did not show the panic screen"
    cat "$PANIC_OUT"
    fail=1
fi
rm -f "$PANIC_OUT"

if [ "$fail" -ne 0 ]; then
    echo "--- serial output ---"
    cat "$OUT"
    exit 1
fi
echo "All checks passed."
