#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Puts elrs-pocket into the Cardputer Zero's launcher (on the board, as root), from the folder packaging/package.sh made:
#   sudo ./install.sh             install or update
#   sudo ./install.sh --remove    take it out again; the settings (~/.config/elrs-pocket) stay
set -eu
cd "$(dirname "$0")"
A=/usr/share/APPLaunch L=/usr/local/lib/elrs-pocket
exec 9> /run/elrs-pocket.lock
flock -w 10 9 || { echo "the app is running: leave it first"; exit 1; } # (it needs its scripts to give the Wi-Fi back)
if [ "${1:-}" = "--remove" ]; then
	rm -f $A/bin/elrs-pocket $A/applications/elrs-pocket.desktop $A/share/images/elrs-pocket.png /etc/sudoers.d/elrs-pocket
	rm -rf $L
	echo removed
	exit 0
fi
for ko in brcmfmac brcmfmac-cyw; do
	have=$(modinfo -F vermagic ./$ko.ko | cut -d' ' -f1)
	[ "$have" = "$(uname -r)" ] || { echo "$ko.ko is for the kernel '$have', this is $(uname -r)"; exit 1; }
done
for f in elrs-pocket elrs-pocket.png elrs-pocket.sudoers elrs-pocket.desktop elrs-radio elrs-radio.sh usb-serial.sh sdr-up.sh sdr-down.sh patch_fw.py chip.sh LICENSE NOTICE.txt armed.wav disarm.wav rssi_org.wav rssi_red.wav swalert.wav telemco.wav telemko.wav telemok.wav warnng.wav; do
	[ -s ./$f ] || { echo "$f is missing: nothing has been changed"; exit 1; }
done
visudo -cqf ./elrs-pocket.sudoers # (a broken file in sudoers.d breaks sudo)
install -d -m 755 $L # (root runs these: nobody else may write them)
install -m 755 elrs-radio elrs-radio.sh usb-serial.sh sdr-up.sh sdr-down.sh patch_fw.py $L/
install -m 644 chip.sh brcmfmac.ko brcmfmac-cyw.ko LICENSE $L/
rm -rf $L/sounds
install -d -m 755 $L/sounds
install -m 644 ./*.wav NOTICE.txt $L/sounds/
install -m 755 elrs-pocket $A/bin/elrs-pocket
install -m 644 elrs-pocket.png $A/share/images/elrs-pocket.png
install -m 440 elrs-pocket.sudoers /etc/sudoers.d/elrs-pocket
install -m 644 elrs-pocket.desktop $A/applications/elrs-pocket.desktop
sync # (this board is often just switched off)
echo "installed: ELRS is in the launcher"
