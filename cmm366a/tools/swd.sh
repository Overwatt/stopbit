#!/bin/sh
# Run openocd commands against the CMM366A's STM32F205 without resetting or halting it.
# usage: tools/swd.sh 'cmd' 'cmd' ...   (wrap reads as: echo [mdw ADDR N])
# The SWD host (ST-LINK attached, sudo for openocd) is $CMM_SWD_HOST.
A=""; for c in "$@"; do A="$A -c '$c'"; done
ssh "${CMM_SWD_HOST:-swd-host}" "sudo timeout 120 openocd -f interface/stlink.cfg -f target/stm32f2x.cfg \
 -c 'adapter speed 1800' -c 'gdb_port disabled' -c 'tcl_port disabled' -c 'telnet_port disabled' \
 -c init $A -c shutdown" 2>&1 | sed -E '1,/clock speed/d'
