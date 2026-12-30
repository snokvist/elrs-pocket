#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The radio, as root (packaging/elrs-pocket.sudoers lets the app run this one file, without arguments): the board's Wi-Fi chip in SDR
# mode, the USB-C port as a serial port, the radio program; and everything back as it was when that has ended, however it ended.
# In and out: the lines of src/radio/main.cpp; the last one "wifi TEXT" if the Wi-Fi did not come back.
cd "$(dirname "$(readlink -f "$0")")" || exit 1
trap '' INT TERM HUP PIPE
exec 9> /run/elrs-pocket.lock
flock -w 20 9 || { echo "error it is running already"; exit 1; } # (one that is just ending takes some seconds)
exec 8> /run/wsdr-pocket-elrs.lock # (wsdr-pocket's own ELRS page wants the same chip)
flock -w 20 8 || { echo "error the Wi-Fi chip is in use by wsdr-pocket"; exit 1; }
./elrs-radio --wanted || exit 0 # (the app was left while this waited)
echo "state starting"
top=/sys/class/leds/ext_5v_out/brightness # the top connector's 5 V output, which its UART needs
mark=/run/elrs-pocket.top # there from before it can be switched on until it is off again
was=$(cat "$top" 2> /dev/null) || top=
[ -z "$top" ] || [ ! -e $mark ] || { echo 0 > "$top" && was=0; } # (left on: this script was killed too)
[ "$was" != 0 ] || true > $mark # (not ":", which would end the script if that failed)
top_off() { # (the radio program does that itself, unless it was killed. Whoever else switched it on meanwhile: off is safe)
	[ "$was" != 0 ] || { echo 0 > "$top" && rm -f $mark; }
}
if out=$(./sdr-up.sh "$PWD" 2>&1); then
	usb=$(./usb-serial.sh up 2> /dev/null) || usb=
	./elrs-radio ${usb:+--usb "$usb"} --uart /dev/serial0 ${top:+--top "$top"}
	top_off
	./usb-serial.sh down 2> /dev/null
else
	top_off
	echo "error $(echo "$out" | tail -n 1)"
	# refused before it touched anything (modules for another kernel, say): the Wi-Fi is as it was, leave it alone
	ls /sys/kernel/debug/ieee80211/phy*/wsdr_ops > /dev/null 2>&1 || ! ls -d /sys/bus/sdio/drivers/brcmfmac/*/net/* > /dev/null 2>&1 || exit 0
fi
out=$(./sdr-down.sh 2>&1) || echo "wifi $(echo "$out" | tail -n 1)"
