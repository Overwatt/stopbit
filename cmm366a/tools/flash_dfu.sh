#!/bin/sh
# Write an image to the STM32F205 through the ST ROM bootloader (USB DFU), then start it.
# usage: tools/flash_dfu.sh build/cmm366a-factory.bin
#        tools/flash_dfu.sh --any build/bringup.bin      (a file that isn't firmware)
#
# Only a file that starts with the loader ("CMLD" at 0x2A0) is written unless --any: an update
# file or a bare app, written at 0x08000000, leaves the board unable to start without the
# BOOT0 button.
#
# If our console is running, it is asked to restart into the bootloader first. Otherwise
# start the bootloader by hand: hold the BOOT0 button and pulse NRST (the supercap keeps
# the chip powered through a USB replug, so a replug alone does not restart it).
set -eu
ANY=0
if [ "${1:-}" = "--any" ]; then ANY=1; shift; fi
IMG=${1:?usage: tools/flash_dfu.sh [--any] <image.bin>}
if [ "$ANY" = 0 ] && [ "$(dd if="$IMG" bs=1 skip=672 count=4 2>/dev/null)" != "CMLD" ]; then
  echo "$IMG doesn't start with the loader (CMLD at 0x2A0). Written at 0x08000000 it would leave the" >&2
  echo "board unable to start without the BOOT0 button. Use build/cmm366a-factory.bin, or --any for a" >&2
  echo "file that isn't firmware (bringup.bin)." >&2
  exit 1
fi
DIR=$(cd "$(dirname "$0")" && pwd)

if ! dfu-util -l 2>/dev/null | grep -q '0483:df11'; then
  if PORT=$("$DIR/console.py" --port 2>/dev/null); then
    echo "asking the running firmware on $PORT to restart into the bootloader"
    printf 'dfu\r' > "$PORT" || true
  fi
  echo "waiting for the bootloader (0483:df11)"
  i=0
  until dfu-util -l 2>/dev/null | grep -q '0483:df11'; do
    i=$((i + 1)); [ $i -gt 40 ] && { echo "no bootloader on USB"; exit 1; }
    perl -e 'select(undef,undef,undef,0.25)'
  done
fi

# dfu-util erases the sectors it writes; :leave starts the new image at 0x08000000. Its output
# goes to a file first, so its exit status is what this script returns (a pipe would return
# grep's), then it is shown without the banner.
out=$(mktemp) || exit 1
trap 'rm -f "$out"' EXIT
status=0
dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D "$IMG" > "$out" 2>&1 || status=$?
grep -v -E '^(Copyright|This program|Please report|$)' "$out" || true
if [ "$status" -ne 0 ]; then
  echo "dfu-util failed (exit status $status): the flash may not have been written" >&2
  exit "$status"
fi
