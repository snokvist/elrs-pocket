#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Builds the transmitter's on-chip programs into ../cyw43_tx_fw.h (checked in, so that only a change to them needs the compiler).
# Any Cortex-M3 toolchain: CROSS=arm-none-eabi- , or Debian's arm-linux-gnueabihf- as by default.
set -eu
cd "$(dirname "$0")"
C=${CROSS:-arm-linux-gnueabihf-}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
python3 ../firmware/psm.py seq.psm -o "$T/seq.bin" > /dev/null
python3 ../firmware/ddc.py 4 short > "$T/ddc.psm"; python3 ../firmware/psm.py "$T/ddc.psm" -o "$T/ddc.bin" > /dev/null
"${C}gcc" -mcpu=cortex-m3 -mthumb -mfloat-abi=soft -Os -Wall -Wno-misleading-indentation -ffreestanding -fno-builtin -fno-jump-tables -nostdlib -c tx.c -o "$T/tx.o"
"${C}ld" -e entry -T ../firmware/link.ld -o "$T/tx.elf" "$T/tx.o"
"${C}objcopy" -O binary "$T/tx.elf" "$T/tx.bin"
[ "$(stat -c %s "$T/tx.bin")" -le 5888 ] || { echo "tx.bin is over its 5888 bytes: the hook comes after it"; exit 1; }
python3 - "$T" > "$T/out.h" <<'P'
import struct, sys
print("// SPDX-License-Identifier: GPL-2.0-only\n// Made by chip/tx/build.sh from tx.c and seq.psm: do not edit.\n#pragma once\n#include <cstdint>\n\nnamespace wsdr::cyw43_tx_fw {")
for n in ("tx", "seq", "ddc"):
    b = open(f"{sys.argv[1]}/{n}.bin", "rb").read()
    print(f"inline constexpr uint32_t {n}_bytes = {len(b)};")
    b += b"\0" * (-len(b) % 4)
    w = struct.unpack(f"<{len(b) // 4}I", b)
    print(f"inline constexpr uint32_t {n}[] = {{")
    for i in range(0, len(w), 10):
        print("    " + ", ".join(f"0x{v:08x}" for v in w[i:i + 10]) + ",")
    print("};")
print("} // namespace wsdr::cyw43_tx_fw")
P
mv "$T/out.h" ../cyw43_tx_fw.h
echo "chip/cyw43_tx_fw.h: tx $(stat -c %s "$T/tx.bin") bytes, PSM $(stat -c %s "$T/seq.bin") bytes"
