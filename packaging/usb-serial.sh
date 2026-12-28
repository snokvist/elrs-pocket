#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The right USB-C port as a serial port to a computer (a CDC ACM device: /dev/ttyACM* there, a COM port). Root.
#   usb-serial.sh up      makes it, and says which terminal it is here (/dev/ttyGS0)
#   usb-serial.sh down    takes it away
# The computer sees it while the USB switch on the board's left side is at "slave" (left/up). At "host" it waits, and the USB sockets and
# Ethernet work as always.
set -eu
C=/sys/kernel/config/usb_gadget G=/sys/kernel/config/usb_gadget/elrs-pocket

down() {
	[ -d $G ] || return 0
	echo "" > $G/UDC 2>/dev/null || true
	rm -f $G/configs/c.1/acm.usb0
	for d in configs/c.1/strings/0x409 configs/c.1 functions/acm.usb0 strings/0x409 ""; do [ ! -d "$G/$d" ] || rmdir "$G/$d"; done
}

case "${1:-}" in
down) down ;;
up)
	modprobe libcomposite
	udc=$(ls /sys/class/udc 2>/dev/null | head -n 1)
	[ -n "$udc" ] || { echo "no USB device controller" >&2; exit 1; }
	down
	for g in $C/*/UDC; do
		[ ! -e "$g" ] || [ -z "$(cat "$g")" ] || { echo "the USB port is in use as a device already (ADB?)" >&2; exit 1; }
	done
	trap 'down' EXIT
	mkdir -p $G/strings/0x409 $G/configs/c.1/strings/0x409 $G/functions/acm.usb0
	echo 0x1d6b > $G/idVendor	# the Linux Foundation's, for gadgets of several functions
	echo 0x0104 > $G/idProduct
	echo elrs-pocket > $G/strings/0x409/manufacturer
	echo "ELRS CRSF" > $G/strings/0x409/product
	sha256sum /etc/machine-id | cut -c1-12 > $G/strings/0x409/serialnumber
	echo CRSF > $G/configs/c.1/strings/0x409/configuration
	echo 100 > $G/configs/c.1/MaxPower
	ln -s $G/functions/acm.usb0 $G/configs/c.1/
	echo "$udc" > $G/UDC
	tty=/dev/ttyGS$(cat $G/functions/acm.usb0/port_num)
	for _ in 1 2 3 4 5 6 7 8 9 10; do [ -e "$tty" ] && break; sleep .1; done
	[ -e "$tty" ] || { echo "$tty does not appear" >&2; exit 1; }
	trap - EXIT
	echo "$tty"
	;;
*) sed -n '3,8s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
