#!/bin/sh
# Every host test: built with the address and undefined-behaviour checks, run, stop at the first failure.
#   tests/host.sh            (CC=gcc tests/host.sh to use another compiler)
cd "$(dirname "$0")/.." || exit 1
CC=${CC:-cc}
O=${TMPDIR:-/tmp}/cmmhost; mkdir -p "$O"
SAN="-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra"
fail=0
t() {   # name, then flags and sources
  n=$1; shift
  if ! $CC $SAN "$@" -o "$O/$n" 2> "$O/$n.build"; then echo "$n: BUILD FAILED"; cat "$O/$n.build"; fail=1; return; fi
  if out=$(ASAN_OPTIONS=detect_leaks=0 "$O/$n" 2>&1); then echo "$n: $(echo "$out" | tail -1)"; else echo "$n: FAILED"; echo "$out" | tail -20; fail=1; fi
}
t config -I../src/lib -Isrc/app tests/test_config.c src/app/config.c ../src/lib/acl.c ../src/lib/ip4.c
t at     -I../src/lib -Isrc/app tests/test_at.c src/app/at.c ../src/lib/ip4.c
t net    -I../src/lib -Isrc/app tests/test_net.c src/app/net.c src/app/at.c ../src/lib/ip4.c
t gate   -I../src/lib -Isrc/app tests/test_gate.c src/app/gate.c ../src/lib/signreq.c ../src/lib/sha256.c
t proto  -I../src/lib -Isrc/app tests/test_proto.c src/app/proto.c src/app/config.c ../src/lib/acl.c ../src/lib/ip4.c ../src/lib/sha256.c ../src/lib/signreq.c
t http   -I../src/lib -Isrc/app tests/test_http.c src/app/http.c
t modlog -I../src/lib -Isrc/app tests/test_modlog.c src/app/modlog.c src/app/at.c ../src/lib/ip4.c
t blink  -Isrc/app tests/test_blink.c src/app/blink.c
t onoff  -Isrc/app tests/test_onoff.c src/app/onoff.c
t relay  -Isrc/app tests/test_relay.c src/app/relay.c src/app/onoff.c
t inputs -Isrc/app tests/test_inputs.c src/app/inputs.c
t cmm    -I../src/lib -Isrc/app tests/test_cmm.c src/app/cmm.c src/app/config.c ../src/lib/acl.c ../src/lib/ip4.c
t hsc941 -I../src/lib -Isrc/app tests/test_hsc941.c src/app/hsc941.c
t gateway -I../src/lib -Isrc/app -Isrc/hw tests/test_gateway.c src/app/gateway.c src/app/config.c ../src/lib/modbus.c ../src/lib/acl.c ../src/lib/ip4.c
t poll   -I../src/lib -Isrc/app tests/test_poll.c src/app/poll.c src/app/hsc941.c
t mqtt_pkt -I../src/lib -Isrc/app tests/test_mqtt_pkt.c src/app/mqtt_pkt.c
t mqtt   -I../src/lib -Isrc/app tests/test_mqtt.c src/app/mqtt.c src/app/mqtt_pkt.c
t ha     -I../src/lib -Isrc/app tests/test_ha.c src/app/ha.c src/app/hsc941.c src/app/mqtt.c src/app/mqtt_pkt.c src/app/relay.c src/app/onoff.c src/app/inputs.c src/app/cmm.c
t slots  -I../src/lib -Isrc/app tests/test_slots.c src/app/slots.c ../src/lib/sha256.c
t fwup   -I../src/lib -Isrc/app tests/test_fwup.c src/app/fwup.c src/app/slots.c ../src/lib/sha256.c ../src/lib/signreq.c
# web.c with the page the firmware embeds; the board, net and the rest are test_web.c's stubs.
mkdir -p "$O/gen" && python3 -I tools/embed_web.py web/index.html "$O/gen/web_page.h"
t web    -I../src/lib -Isrc/app -Isrc/hw -I"$O/gen" tests/test_web.c src/app/web.c src/app/http.c src/app/gate.c \
         src/app/proto.c src/app/config.c src/app/fwup.c src/app/slots.c ../src/lib/acl.c ../src/lib/ip4.c \
         ../src/lib/sha256.c ../src/lib/signreq.c
if out=$(python3 -I tests/test_cmm_image.py 2>&1); then echo "cmm_image: $(echo "$out" | tail -1)"; else echo "cmm_image: FAILED"; echo "$out" | tail -20; fail=1; fi
if out=$(python3 -I tests/test_check_ramfunc.py 2>&1); then echo "check_ramfunc: $(echo "$out" | tail -1)"; else echo "check_ramfunc: FAILED"; echo "$out" | tail -20; fail=1; fi
# A factory file from tools/cmm_image.py, read back by slots.c: the two agree on the record.
if out=$(python3 -I tests/test_cmm_image.py --factory "$O/factory.bin" 2>&1 && ASAN_OPTIONS=detect_leaks=0 "$O/slots" "$O/factory.bin" 2>&1); then
  echo "factory file: $(echo "$out" | tail -1)"; else echo "factory file: FAILED"; echo "$out" | tail -20; fail=1; fi
# Safety (the spec): the CMM's own Modbus requests are poll's two reads. Only gateway.c calls
# modbus_local, once; only main.c calls gateway_local, once (passing poll's requests). Only
# gateway.c sends on the controller's line (uart.c defines line_write; uart.h declares it).
# Only main.c drives the relay; outside main.c and board.[ch] nothing in src may mention board_relay
# or board_relay_enable at all (comments included). board.c makes PC0 an output in one place.
# The inputs (PA6, PA7) are read only: board.c never makes either an output.
# Only main.c drives the USB host port's 5 V after board_init: outside main.c and board.[ch]
# nothing in src may mention board_usb_power. board.c makes PC8 an output in one place, high
# (off), writes it in one place (board_usb_power) and never lists it in the LED table (leds()
# would drive it on every pass).
own=$(grep -rn 'modbus_local(' src/app src/hw | grep -v '^src/app/gateway\.c:')
k=$(grep -c 'modbus_local(' src/app/gateway.c)
via=$(grep -rn 'gateway_local(' src/app src/hw | grep -v -e '^src/app/gateway\.[ch]:' -e '^src/app/main\.c:')
m=$(grep -c 'gateway_local(' src/app/main.c)
lw=$(grep -rn 'line_write(' src/app src/hw | grep -v -e '^src/app/gateway\.c:' -e '^src/hw/uart\.[ch]:')
rel=$(grep -rnwE 'board_relay(_enable)?' src | grep -v -e '^src/app/main\.c:' -e '^src/hw/board\.[ch]:')
usb=$(grep -rnw 'board_usb_power' src | grep -v -e '^src/app/main\.c:' -e '^src/hw/board\.[ch]:')
p8=$(grep -c 'pin_out(2, 8,' src/hw/board.c)
p8off=$(grep -c 'pin_out(2, 8, 1)' src/hw/board.c)
pw8=$(grep -c 'pin_write(2, 8,' src/hw/board.c)
led8=$(grep -cE '\{ *2, *8 *\}' src/hw/board.c)
po=$(grep -c 'pin_out(2, 0' src/hw/board.c)
pin=$(grep -cE 'pin_out\(0, [67][,)]' src/hw/board.c)
if [ -n "$own$via$lw$rel$usb" ] || [ "$k" -ne 1 ] || [ "$m" -ne 1 ] || [ "$po" -ne 1 ] || [ "$pin" -ne 0 ] ||
   [ "$p8" -ne 1 ] || [ "$p8off" -ne 1 ] || [ "$pw8" -ne 1 ] || [ "$led8" -ne 0 ]; then
  echo "safety: FAILED (modbus_local outside gateway.c, gateway_local outside main.c, line_write outside gateway.c,"
  echo "  board_relay or board_relay_enable named outside main.c and board.[ch], or PC0 made an output"
  echo "  other than in one place in board.c, or PA6/PA7 (the inputs) made an output, or board_usb_power"
  echo "  named outside main.c and board.[ch], or PC8 made an output other than once, high, written other"
  echo "  than by board_usb_power, or listed as an LED, in board.c)"
  echo "$own$via$lw$rel$usb"; fail=1
else echo "safety: ok"; fi
exit $fail
