#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# The whole package, as it is released. On Debian 13 for arm64 (a Raspberry Pi with 64 bits, or a container), as root, as it installs what it
# needs. Not on the Cardputer Zero: it has too little memory.
#   packaging/build-all.sh OUT
set -eu
[ $# = 1 ] || { sed -n '3,5s/^# \{0,1\}//p' "$0"; exit 2; }
r=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$1"
out=$(cd "$1" && pwd)
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
apt-get install -y -q --no-install-recommends ca-certificates git build-essential cmake pkg-config libfftw3-dev
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cmake -S "$r" -B "$t/build" -DCMAKE_CXX_FLAGS=-mcpu=cortex-a53 -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc"
cmake --build "$t/build" -j"$(nproc)"
"$t/build/link_test"
"$r/packaging/package.sh" "$t/build" "$out"
