#!/bin/sh
# Boots the kernel on QEMU's Raspberry Pi 3 (its Pi 4 is not in every release) with the USB side
# replaced by selftest.h. Run ../../build.sh first. Needs qemu-system-aarch64.
set -eu
pi=$(cd "$(dirname "$0")/../.." && pwd)
work=${WORK:-$pi/../../work-linux}; t=$work/selftest
rm -rf "$t"; mkdir -p "$t"
cp -r "$work/circle" "$t/circle"
opt="-O2 -DARM_ALLOW_MULTI_CORE -DKERNEL_STACK_SIZE=0x200000 -DKERNEL_MAX_SIZE=0x400000 -DRIG_SELFTEST -fno-pie -fno-stack-protector \
-mno-outline-atomics -U_FORTIFY_SOURCE -fno-asynchronous-unwind-tables"
mk() { make -s -j"$(nproc)" AARCH=64 RASPPI=3 PREFIX64="${PREFIX64:-aarch64-linux-gnu-}" OPTIMIZE="$opt" "$@" >/dev/null; }
rm -rf "$t/circle/addon/wlan"
for d in lib lib/sched lib/sound lib/usb lib/input lib/fs lib/net addon/SDCard addon/fatfs; do
    mk -C "$t/circle/$d" clean; mk -C "$t/circle/$d"
done
mkdir -p "$t/repo/tonex-one"; cp -r "$pi" "$t/repo/raspberry-pi"; ln -s "$pi/../tonex-one/nam-a2" "$t/repo/tonex-one/nam-a2"
cd "$t/repo/raspberry-pi"; mk CIRCLEHOME="$t/circle" clean; rm -rf engine/build; mk CIRCLEHOME="$t/circle" CAPTURE="${1:-}"
timeout 400 qemu-system-aarch64 -M raspi3b -cpu cortex-a72 -kernel kernel8.img -append "logdev=ttyS1 loglevel=4" \
    -serial stdio -display none > "$t/log.txt" 2>&1 &
q=$!; n=0
while [ $n -lt 390 ] && ! grep -qE "PASSED|FAILED|stopped|did not|assert|xception" "$t/log.txt"; do sleep 1; n=$((n+1)); done
kill $q 2>/dev/null || true
grep -vE "^$" "$t/log.txt" | tail -30; grep -q PASSED "$t/log.txt"
