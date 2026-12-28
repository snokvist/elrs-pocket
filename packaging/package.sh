#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Everything the board needs, in one folder: copy it there and run its install.sh.
#   package.sh BUILD OUT      BUILD: where cmake built for the board. The driver: chip/driver/build.sh first
set -eu
[ $# = 2 ] || { sed -n '3,4s/^# \{0,1\}//p' "$0"; exit 2; }
r=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$2"
cp "$1/elrs-pocket" "$1/elrs-radio" "$r"/packaging/install.sh "$r"/packaging/elrs-radio.sh "$r"/packaging/usb-serial.sh "$r"/packaging/elrs-pocket.* \
	"$r"/chip/tools/* "$r"/chip/driver/build/brcmfmac.ko "$r"/chip/driver/build/brcmfmac-cyw.ko "$r"/third_party/edgetx-sounds/*.wav "$r"/third_party/edgetx-sounds/NOTICE.txt "$r"/LICENSE "$2/"
echo "$2: $(ls "$2" | wc -l) files, $(du -sh "$2" | cut -f1)"
