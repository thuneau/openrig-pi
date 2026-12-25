#!/bin/sh
# Builds the Pi 4 kernel on Linux. Needs an AArch64 GCC (Ubuntu: gcc-aarch64-linux-gnu and
# g++-aarch64-linux-gnu) and the Circle fork beside this repository. Usage: ./build.sh [circle folder] [A2 capture.nam]
# RIG_PUBLIC=1 ./build.sh leaves out owner.h, your own public key for rig.cjs (`node rig.cjs --prepare` writes
# it). Without it the Pi obeys only apps that were paired with the code on its screen.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "${1:-$here/../../circle}" && pwd)
rev=1d425d1
capture=${2:-}
[ -z "$capture" ] || capture=$(realpath "$capture")
work=${WORK:-$here/../../work-linux}
if [ ! -f "$work/circle/Rules.mk" ]; then
    mkdir -p "$work/circle"
    git -C "$src" archive "$rev" | tar -x -C "$work/circle"
    # A disconnected multipart client must not leave a stale data pointer (same fix as Build.ps1).
    sed -i 's/^\([[:space:]]*\)m_bMultipartFormDataAvailable = FALSE;/&\n\1m_pMultipartPointer = 0; \/\/ rig reset/' "$work/circle/lib/net/httpdaemon.cpp"
    grep -q 'rig reset' "$work/circle/lib/net/httpdaemon.cpp"
    # Any USB audio interface: its own sample format, 48 kHz ranges, bigger descriptors.
    patch -s -p1 -d "$work/circle" < "$here/usb/circle.patch"
fi
# WiFi: Circle's driver, the WPA code it uses and the Pi 4's WiFi chip firmware, at fixed versions.
hostap=966cab4a3bc958e7ff304a46d91a6172a1bfecaf
firmware=c9d3ae6584ab79d19a4f94ccf701e888f9f87a53
if [ ! -f "$work/circle/addon/wlan/rig_firmware.h" ]; then
    [ -d "$work/hostap" ] || git clone -q https://github.com/rsta2/hostap "$work/hostap"
    [ -d "$work/firmware-nonfree" ] || git clone -q --filter=blob:none --no-checkout https://github.com/RPi-Distro/firmware-nonfree "$work/firmware-nonfree"
    mkdir -p "$work/circle/addon/wlan/hostap" "$work/wifi"
    git -C "$work/hostap" archive "$hostap" src wpa_supplicant | tar -x -C "$work/circle/addon/wlan/hostap"
    fw() { git -C "$work/firmware-nonfree" show "$firmware:debian/config/brcm80211/$1" > "$work/wifi/$2"; }
    fw cypress/cyfmac43455-sdio-minimal.bin brcmfmac43455-sdio.bin
    fw brcm/brcmfmac43455-sdio.txt brcmfmac43455-sdio.txt
    fw cypress/cyfmac43455-sdio.clm_blob brcmfmac43455-sdio.clm_blob
    cp "$here/wifi/p9chan.cpp" "$work/circle/addon/wlan/p9chan.cpp"
    cp "$here/wifi/inflate.h" "$work/circle/addon/wlan/rig_inflate.h"
    python3 "$here/wifi/pack.py" "$work/wifi/firmware.bin" "$work/wifi/brcmfmac43455-sdio.bin" "$work/wifi/brcmfmac43455-sdio.txt" "$work/wifi/brcmfmac43455-sdio.clm_blob"
    cp "$work/wifi/firmware.bin.h" "$work/circle/addon/wlan/rig_firmware.h"
fi
mkdir -p "$here/wifi/build"; cmp -s "$work/wifi/firmware.bin" "$here/wifi/build/firmware.bin" || cp "$work/wifi/firmware.bin" "$here/wifi/build/firmware.bin"
opt="-O2 -DRIG_GC -DREALTIME -DARM_ALLOW_MULTI_CORE -DKERNEL_STACK_SIZE=0x200000 -DKERNEL_MAX_SIZE=0x400000 \
-DHEAP_BLOCK_BUCKET_SIZES=0x40,0x400,0x1000,0x4000,0x10000,0x40000,0x80000,0x100000,0x210000 \
-fno-pie -fno-stack-protector -mno-outline-atomics -U_FORTIFY_SOURCE -fno-asynchronous-unwind-tables"
prefix=${PREFIX64:-aarch64-linux-gnu-}
mk() { make -s -j"$(nproc)" AARCH=64 RASPPI=4 PREFIX64="$prefix" GC_SECTIONS=1 OPTIMIZE="$opt" "$@"; }
# Circle's make does not notice changed options
if [ "$(cat "$work/options" 2>/dev/null)" != "$opt" ]; then
    find "$work/circle" -name "*.o" -o -name "*.a" -o -name "*.d" | xargs -r rm -f
    rm -f "$here"/*.o "$here"/vendor/*.o; echo "$opt" > "$work/options"
fi
rm -f "$here/engine/build/capture.bin" "$here/engine/build/default_capture.o"
for d in lib lib/sched lib/sound lib/usb lib/input lib/fs lib/net addon/SDCard addon/fatfs addon/wlan; do
    mk -C "$work/circle/$d" >/dev/null
done
mk -C "$work/circle/addon/wlan/hostap/wpa_supplicant" -f Makefile.circle >/dev/null
cd "$here"
rm -f kernel.o
mk CIRCLEHOME="$work/circle" RIG_WIFI=1 RIG_PUBLIC="${RIG_PUBLIC:-}" CAPTURE="$capture"
size=$(wc -c < kernel8-rpi4.img)
end=$("${prefix}nm" kernel8-rpi4.elf | awk '$3=="_end"{print $1}')
# Circle reserves KERNEL_MAX_SIZE (4 MB) for the kernel from 0x80000. The network upload takes at most 2 MB.
[ "$size" -le 2097152 ] && [ $((0x$end)) -le $((0x480000)) ] || { echo "Kernel too large: $size bytes, ends at 0x$end" >&2; exit 1; }
echo "kernel8-rpi4.img: $size bytes, memory used up to 0x$end of 0x480000"
