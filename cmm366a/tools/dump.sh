#!/bin/sh
# Back up the CMM366A's STM32F205 over SWD. Read-only: no reset, no halt, no writes.
#
# 1. Reads DBGMCU_IDCODE and FLASH_OPTCR. Stops unless the chip is an F2 with RDP level 0.
# 2. Reads flash (512 KB), OTP (528 bytes) and the option bytes (16 bytes) twice.
# 3. Stops if the two reads differ. Otherwise keeps one copy on the SWD host
#    (~/cmm366a_dumps/<time>/) and one here (dumps/<time>/, gitignored), with SHA256SUMS.
#
# The dumps hold the chip UID, the module's cloud login and any WiFi settings: never commit them.
set -eu
HOST="${CMM_SWD_HOST:-swd-host}"
TS=$(date +%Y%m%d-%H%M%S)
RDIR="cmm366a_dumps/$TS"
LDIR="$(cd "$(dirname "$0")/.." && pwd)/dumps/$TS"
OCD="sudo timeout 300 openocd -f interface/stlink.cfg -f target/stm32f2x.cfg \
 -c 'adapter speed 1800' -c 'gdb_port disabled' -c 'tcl_port disabled' -c 'telnet_port disabled' -c init"

echo "== checking the chip and read protection"
OUT=$(ssh "$HOST" "$OCD -c 'echo IDCODE=[mdw 0xE0042000]' -c 'echo OPTCR=[mdw 0x40023C14]' \
 -c 'echo FSIZE=[mdh 0x1FFF7A22]' -c shutdown" 2>&1) || { echo "$OUT" | tail -5; exit 1; }
echo "$OUT" | grep -E '^(IDCODE|OPTCR|FSIZE)=|Target voltage'
idcode=$(echo "$OUT" | sed -n 's/^IDCODE=0x[0-9a-fA-F]*: *\([0-9a-fA-F]*\).*/\1/p')
optcr=$(echo "$OUT" | sed -n 's/^OPTCR=0x[0-9a-fA-F]*: *\([0-9a-fA-F]*\).*/\1/p')
[ -n "$idcode" ] && [ -n "$optcr" ] || { echo "could not read IDCODE or OPTCR: stop"; exit 1; }
dev=$(( 0x$idcode & 0xFFF ))
rdp=$(( (0x$optcr >> 8) & 0xFF ))
wdgsw=$(( (0x$optcr >> 5) & 1 ))
printf 'DEV_ID 0x%03x, RDP byte 0x%02x, WDG_SW %d\n' "$dev" "$rdp" "$wdgsw"
[ "$dev" -eq $((0x411)) ] || { echo "not an STM32F2 (DEV_ID 0x411): stop"; exit 1; }
if [ "$rdp" -ne $((0xAA)) ]; then
  [ "$rdp" -eq $((0xCC)) ] && echo "RDP level 2: SWD reads are impossible. Stop." \
                           || echo "RDP level 1: flash is read-protected. Stop and tell the user."
  exit 2
fi
[ "$wdgsw" -eq 0 ] && echo "note: WDG_SW=0, the hardware watchdog is always on"

echo "== reading twice into $HOST:~/$RDIR"
ssh "$HOST" "mkdir -p ~/$RDIR"
for n in 1 2; do
  ssh "$HOST" "cd ~/$RDIR && $OCD \
   -c 'dump_image flash$n.bin 0x08000000 0x80000' \
   -c 'dump_image otp$n.bin 0x1FFF7800 528' \
   -c 'dump_image optbytes$n.bin 0x1FFFC000 16' -c shutdown" 2>&1 | grep -E 'dumped|Error' || true
done
ssh "$HOST" "cd ~/$RDIR && sudo chown \$(id -u):\$(id -g) *.bin && \
 for f in flash otp optbytes; do cmp \${f}1.bin \${f}2.bin || exit 3; done && \
 for f in flash otp optbytes; do mv \${f}1.bin \$f.bin; rm \${f}2.bin; done && \
 sha256sum flash.bin otp.bin optbytes.bin > SHA256SUMS && ls -l && cat SHA256SUMS" \
 || { echo "the two reads differ, or a read failed: nothing kept as a backup"; exit 3; }

echo "== copying to $LDIR"
mkdir -p "$LDIR"
scp -q "$HOST:~/$RDIR/*" "$LDIR/"
(cd "$LDIR" && shasum -a 256 -c SHA256SUMS)
