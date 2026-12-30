#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The whole package from public parts, as it is released: the kernel's headers, the driver, the programs. On Debian 13 for arm64 (a Raspberry
# Pi with 64 bits, or a container), as root, as it installs what it needs. Not on the Cardputer Zero: it has too little memory.
#   packaging/build-all.sh OUT
set -eu
[ $# = 1 ] || { sed -n '3,5s/^# \{0,1\}//p' "$0"; exit 2; }
r=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$1"
out=$(cd "$1" && pwd)
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
apt-get install -y -q --no-install-recommends ca-certificates curl git build-essential cmake pkg-config libfftw3-dev kmod patch bc
K=6.18.39+rpt V=1:6.18.39-1+rpt1
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
# The headers of exactly the kernel that M5Stack's images have, from Raspberry Pi's archive
while read -r sum name arch; do
	f=${name}_${V#*:}_$arch.deb
	curl -fsSL -o "$t/$f" "https://archive.raspberrypi.com/debian/pool/main/l/linux/$f"
	echo "$sum  $t/$f" | sha256sum -c --quiet
done <<L
cead9306c9f655af09cb5517477113406b070e26e55f167704e6ba45e4582370 linux-base-$K-rpi-v8 arm64
5904d2c6a3e8fafe75ce3d53d86220b8057290d86cb95a96ad787a6900f4b344 linux-headers-$K-common-rpi all
e5e5619d9d048dd43ec5db90a09aeb563596a7b1c4d2bbeeae3f69cec1301813 linux-headers-$K-rpi-v8 arm64
e3deb75129c67f0eafe5cec64eccc7ec4601890c25788487209fec1a3f605dad linux-kbuild-$K arm64
L
chmod 755 "$t"
apt-get install -y -q --no-install-recommends "$t"/*.deb
# The driver's source: one folder of one commit
git init -q "$t/linux"
git -C "$t/linux" sparse-checkout set drivers/net/wireless/broadcom/brcm80211
git -C "$t/linux" fetch -q --depth 1 --filter=blob:none https://github.com/raspberrypi/linux ba32401d1a428be5a16e4900d03ec8334f8e5a42
git -C "$t/linux" -c advice.detachedHead=false checkout -q FETCH_HEAD
"$r/chip/driver/build.sh" "/usr/src/linux-headers-$K-rpi-v8" "$t/linux/drivers/net/wireless/broadcom/brcm80211"
cmake -S "$r" -B "$t/build" -DCMAKE_CXX_FLAGS=-mcpu=cortex-a53 -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc"
cmake --build "$t/build" -j"$(nproc)"
"$t/build/link_test"
"$r/packaging/package.sh" "$t/build" "$out"
