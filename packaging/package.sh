#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The package for the board: OUT/elrs-pocket_arm64.deb
#   package.sh BUILD OUT      BUILD: where cmake built for the board. The driver: chip/driver/build.sh first (docs/build.md)
set -eu
export TZ=UTC
[ $# = 2 ] || { sed -n '3,4s/^# \{0,1\}//p' "$0"; exit 2; }
r=$(cd "$(dirname "$0")/.." && pwd)
v=$(sed -n 's/^project(elrs_pocket VERSION \([0-9.]*\).*/\1/p' "$r/CMakeLists.txt")
# A build that is not a release's own commit says so, and is older than the release for apt
c=$(git -C "$r" describe --tags --exact-match --match "v$v" 2>/dev/null) || c=
[ -z "$c" ] || [ -n "$(git -C "$r" status --porcelain 2>/dev/null)" ] && v="$v~$(git -C "$r" log -1 --format=%cd.%h --date=format-local:%Y%m%d%H%M%S 2>/dev/null || echo source)"
SOURCE_DATE_EPOCH=$(git -C "$r" log -1 --format=%ct 2>/dev/null || date +%s)
export SOURCE_DATE_EPOCH
mkdir -p "$2"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
L=$t/usr/lib/elrs-pocket A=$t/usr/share/APPLaunch D=$t/usr/share/doc/elrs-pocket
umask 022
chmod 755 "$t"
install -d "$L/sounds" "$A/bin" "$A/applications" "$A/share/images" "$t/usr/lib/systemd/system" "$D" "$t/DEBIAN"
install -m 755 "$1/elrs-radio" "$r/packaging/elrs-radio.sh" "$r/packaging/usb-serial.sh" "$r"/chip/tools/sdr-up.sh "$r"/chip/tools/sdr-down.sh "$r"/chip/tools/patch_fw.py "$L/"
install -m 644 "$r/chip/tools/chip.sh" "$r/chip/driver/build/brcmfmac.ko" "$r/chip/driver/build/brcmfmac-cyw.ko" "$L/"
install -m 644 "$r"/third_party/edgetx-sounds/*.wav "$r/third_party/edgetx-sounds/NOTICE.txt" "$L/sounds/"
install -m 755 "$1/elrs-pocket" "$A/bin/"
install -m 644 "$r/packaging/elrs-pocket.desktop" "$A/applications/"
install -m 644 "$r/packaging/elrs-pocket.png" "$A/share/images/"
install -m 644 "$r/packaging/elrs-pocket.socket" "$r/packaging/elrs-pocket@.service" "$t/usr/lib/systemd/system/"
install -m 644 "$r/LICENSE" "$r/third_party/README.md" "$r"/LICENSES/*.txt "$D/"
install -m 644 "$r/chip/firmware/LICENSE.cyw43-fun" "$D/cyw43-fun-MIT.txt"
install -m 644 "$r/packaging/deb/copyright" "$D/copyright"
for f in preinst postinst prerm postrm; do install -m 755 "$r/packaging/deb/$f" "$t/DEBIAN/"; done
sed -e "s/@VERSION@/$v/" -e "s/@SIZE@/$(du -sk --exclude=DEBIAN "$t" | cut -f1)/" "$r/packaging/deb/control" > "$t/DEBIAN/control"
(cd "$t" && find usr -type f | LC_ALL=C sort | xargs -d '\n' md5sum > DEBIAN/md5sums)
dpkg-deb --root-owner-group -Zxz --build "$t" "$2/elrs-pocket_arm64.deb" > /dev/null
echo "$2/elrs-pocket_arm64.deb: elrs-pocket $v, $(du -h "$2/elrs-pocket_arm64.deb" | cut -f1), for the kernel $(modinfo -F vermagic "$L/brcmfmac.ko" | cut -d' ' -f1)"
