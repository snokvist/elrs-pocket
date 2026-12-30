#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Takes the CYW43439 (M5Stack Cardputer Zero) from the kernel's Wi-Fi driver, and gives its SD controller to programs, by the kernel's own UIO.
# The chip is off then: ../cyw43_host.cpp starts it. Root. The Wi-Fi is off until sdr-down.sh or a restart; nothing installed is changed.
set -eu
. "$(dirname "$(readlink -f "$0")")/chip.sh"
[ -e $D ] || { echo "no Wi-Fi chip at $HOST: this knows the Cardputer Zero only"; exit 1; }
modprobe uio_pdrv_genirq || { echo "this kernel has no uio_pdrv_genirq"; exit 1; }
chip_off
echo uio_pdrv_genirq > $D/driver_override
echo $HOST > $P/uio_pdrv_genirq/bind
[ -n "$(ls $D/uio 2>/dev/null)" ] || { echo "its controller does not get free"; exit 1; }
