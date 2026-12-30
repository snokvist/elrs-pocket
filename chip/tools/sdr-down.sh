#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Back from sdr-up.sh to Wi-Fi: the chip off and on again, and its controller and the chip the kernel's. Root.
set -u
. "$(dirname "$(readlink -f "$0")")/chip.sh"
chip_off || exit 1
printf '\n' > $D/driver_override
modprobe brcmfmac
pinctrl set $WL_ON op dh
sleep .2
echo $HOST > $P/mmc-bcm2835/bind
for _ in $(seq 20); do
	d=$(ls -d /sys/bus/sdio/drivers/brcmfmac/*/net/* 2>/dev/null | head -1)
	[ -n "$d" ] && break
	sleep .3
done
[ -n "$d" ] || { echo "no Wi-Fi interface came back: restart the machine"; exit 1; }
echo "Wi-Fi again: $(basename "$d")"
