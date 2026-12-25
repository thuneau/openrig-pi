#!/bin/sh
# Puts everything a new SD card needs into a folder: ./sdcard.sh <kernel8-rpi4.img> <folder> [circle folder]
# The Raspberry Pi's own start files come from github.com/raspberrypi/firmware, at the version Circle names.
set -eu
here=$(cd "$(dirname "$0")" && pwd); kernel=$1; to=$2; circle=${3:-$here/../../circle}
rev=0641c5bf25d185d5bf25d8dcafd1da6dc8fdbf68
mkdir -p "$to"
for f in start4.elf fixup4.dat bcm2711-rpi-4-b.dtb LICENCE.broadcom COPYING.linux; do
    curl -fsSL -o "$to/$f" "https://raw.githubusercontent.com/raspberrypi/firmware/$rev/boot/$f"
done
p=${PREFIX64:-aarch64-linux-gnu-}; t=$(mktemp -d)
"${p}gcc" -DGIC=1 -c "$circle/boot/armstub/armstub8.S" -o "$t/a.o"
"${p}ld" --section-start=.text=0 "$t/a.o" -o "$t/a.elf"; "${p}objcopy" "$t/a.elf" -O binary "$to/armstub8-rpi4.bin"; rm -r "$t"
cp "$here"/sd/*.txt "$here/LICENSE-GPL-3.0.txt" "$here/wifi/LICENSE-wifi-firmware.txt" "$to/"
cp "$kernel" "$to/kernel8-rpi4.img"
