#!/bin/sh
# Runs the N580 install program over SWD: the install program, the app and the loader go into
# RAM where the stub would put them, with a mailbox that says whether this is a dry run.
#   Default (dry run): the program checks the board, both images and both flash chips, reports
#     in the mailbox and blinks, and writes nothing to flash. Reset the board afterwards to get
#     stock back.
#   --real: NOT a dry run. The program writes the app into a slot of the external flash,
#     confirms it, then writes the loader into the internal flash and restarts. After that the
#     unit runs Stopbit and stock is gone.
# usage: tools/installrun.sh [host-with-stlink] [build-dir] [--hold-switch] [--real]
#   build-dir: build-n580
#   --hold-switch: before starting, drive PD13 (the switch's reset) low. This does NOT test the
#     switch-reset path: board_outputs_init releases PD13 before eth_init runs, so the switch is
#     out of reset again by the time the program looks for a PHY.
#   --real (see above) and --hold-switch may stand anywhere; other --options are refused.
set -e
REAL=0 HOLD=0 HOST= BDIR=
for a in "$@"; do
    case "$a" in
    --real) REAL=1;;
    --hold-switch) HOLD=1;;
    --*) echo "unknown option: $a" >&2; exit 2;;
    *) if [ -z "$HOST" ]; then HOST=$a; elif [ -z "$BDIR" ]; then BDIR=$a
       else echo "too many arguments: $a" >&2; exit 2; fi;;
    esac
done
[ $REAL = 1 ] && echo "--real: this writes the app slot and internal flash"
H=${HOST:-swd-host}
D=$(cd "$(dirname "$0")/.." && pwd)
B=${BDIR:-build-n580}; case "$B" in /*) ;; *) B=$D/$B;; esac
I=$B/installer_ram.bin A=$B/app.bin L=$B/loader_flash.bin
for f in "$I" "$A" "$L"; do [ -f "$f" ] || { echo "missing $f (build $B first)" >&2; exit 1; }; done
w() { xxd -e -s "$2" -l 4 "$1" | awk '{print "0x"$2}'; }
size() { wc -c < "$1" | tr -d ' '; }
T=$(mktemp)
# Loads go in 64 KB pieces (about half a second each), feeding the watchdog on PC10 between
# them: the SP706 resets the chip after about 1.6 s without a toggle, even while halted.
cat > "$T" <<EOF
proc wdi {lvl} { if {\$lvl} { mww 0x58020818 0x00000400 } else { mww 0x58020818 0x04000000 } }
set ::lvl 0
proc feed {} { set ::lvl [expr {!\$::lvl}]; wdi \$::lvl }
proc load {f addr n} {
    for {set o 0} {\$o < \$n} {incr o 0x10000} {
        feed
        load_image \$f \$addr bin [expr {\$addr + \$o}] 0x10000
    }
}
init
reset halt
mmw 0x580244E0 4 0
mmw 0x58020800 0x100000 0x200000
feed
$([ $HOLD = 1 ] && printf 'mmw 0x580244E0 8 0\nmmw 0x58020C00 0x04000000 0x0C000000\nmww 0x58020C18 0x20000000')
mmw 0x580244DC 0xE0000000 0
load app.bin 0x24000000 $(size "$A")
load loader_flash.bin 0x30020000 $(size "$L")
load installer_ram.bin 0x24060000 $(size "$I")
feed
mww 0x3001FF04 $([ $REAL = 1 ] && echo 0 || echo 1)
mww 0x3001FF08 0x24000000
mww 0x3001FF0C $(size "$A")
mww 0x3001FF10 0x30020000
mww 0x3001FF14 $(size "$L")
mww 0x3001FF18 0
mww 0x3001FF1C 0
mww 0x3001FF00 0x4C54534E
reg msp $(w "$I" 0)
reg pc $(w "$I" 4)
reg xPSR 0x01000000
resume
sleep 4000
echo "mailbox: [mdw 0x3001FF00 8]"
shutdown
EOF
ssh "$H" mkdir -p n540_dumps
scp -q "$I" "$A" "$L" "$H":n540_dumps/
scp -q "$T" "$H":n540_dumps/installrun.tcl
rm -f "$T"
ssh "$H" "cd ~/n540_dumps && sudo timeout 90 openocd -f interface/stlink.cfg -f target/stm32h7x.cfg \
 -c 'adapter speed 1800' -c 'gdb_port disabled' -c 'tcl_port disabled' -c 'telnet_port disabled' \
 -f installrun.tcl" 2>&1 | grep -E "mailbox|rror|fail" || true
