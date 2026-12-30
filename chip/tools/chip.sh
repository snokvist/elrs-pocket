# SPDX-License-Identifier: GPL-2.0-only
# For sdr-up.sh and sdr-down.sh: whose the Wi-Fi's SD controller is, and the chip's power. The chip's PLL and radio keep their state over a new
# start of its firmware, so it goes off in between. Off only with no driver on it: brcmfmac does not notice, and can loop for good.
P=/sys/bus/platform/drivers HOST=3f300000.mmcnr WL_ON=41	# Raspberry Pi CM0 / Cardputer Zero
D=/sys/bus/platform/devices/$HOST

unload() {
	# Not while the driver is still starting the chip, which it does after the load has returned: that is a kernel crash
	if ls -d /sys/bus/sdio/drivers/brcmfmac/mmc* > /dev/null 2>&1; then
		for _ in $(seq 30); do ls /sys/bus/sdio/drivers/brcmfmac/mmc*/net 2>/dev/null | grep -q . && break; sleep .3; done
		sleep .5
	fi
	for _ in $(seq 10); do
		lsmod | grep -q "^brcmfmac " || return 0
		timeout 15 rmmod brcmfmac_cyw 2>/dev/null
		timeout 15 rmmod brcmfmac 2>/dev/null && return 0
		sleep .3
	done
	echo "brcmfmac does not unload: restart the machine"
	return 1
}

chip_off() { # and its controller nobody's
	pinctrl get $WL_ON | grep -q WL_ON || { echo "no WL_ON at GPIO $WL_ON: this knows the Cardputer Zero (Raspberry Pi CM0) only"; return 1; }
	# (a program that has it mapped keeps it, whoever is given it then: two at once on one controller)
	! grep -qs /dev/uio /proc/[0-9]*/maps || { echo "a program still uses the Wi-Fi chip: end that first"; return 1; }
	# (were it killed, its DMA can still be waiting, and would take the Wi-Fi's data)
	radio=$(dirname "$(readlink -f "$0")")/elrs-radio
	[ ! -x "$radio" ] || "$radio" --tidy || echo "what the last run left of its DMA is still there: restart the machine if the Wi-Fi does not come back" >&2
	unload || return 1
	for d in mmc-bcm2835 uio_pdrv_genirq; do [ ! -e $P/$d/$HOST ] || echo $HOST > $P/$d/unbind; done
	pinctrl set $WL_ON op dl
	sleep .1
}
