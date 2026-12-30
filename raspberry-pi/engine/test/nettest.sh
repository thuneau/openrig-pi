#!/bin/sh
# The emulated Pi of selftest.sh with a network: the app can connect to 10.99.0.2.
# Needs root for the virtual cable (netcable.py).
# SD=<card image>: an SD card for uploads and settings. OWNER=<owner.h>: a test key's public half.
# Runs for ${SECS:-120} seconds. Its log is in $WORK/nettest/log.txt.
set -eu
pi=$(cd "$(dirname "$0")/../.." && pwd)
work=${WORK:-$pi/../../work-linux}; t=$work/nettest
rm -rf "$t"; mkdir -p "$t"
cp -r "$work/circle" "$t/circle"
opt="-O2 -DARM_ALLOW_MULTI_CORE -DKERNEL_STACK_SIZE=0x200000 -DKERNEL_MAX_SIZE=0x400000 -DRIG_SELFTEST -DRIG_NETTEST ${EXTRA:-} -fno-pie -fno-stack-protector \
-mno-outline-atomics -U_FORTIFY_SOURCE -fno-asynchronous-unwind-tables"
mk() { make -s -j"$(nproc)" AARCH=64 RASPPI=3 PREFIX64="${PREFIX64:-aarch64-linux-gnu-}" OPTIMIZE="$opt" "$@" >/dev/null; }
rm -rf "$t/circle/addon/wlan"
for d in lib lib/sched lib/sound lib/usb lib/input lib/fs lib/net addon/SDCard addon/fatfs; do
    mk -C "$t/circle/$d" clean; mk -C "$t/circle/$d"
done
mkdir -p "$t/repo/tonex-one"; cp -r "$pi" "$t/repo/raspberry-pi"; ln -s "$pi/../tonex-one/nam-a2" "$t/repo/tonex-one/nam-a2"
cd "$t/repo/raspberry-pi"; [ -z "${OWNER:-}" ] || cp "$OWNER" owner.h; mk CIRCLEHOME="$t/circle" clean; rm -rf engine/build; mk CIRCLEHOME="$t/circle" CAPTURE="${1:-}"
python3 engine/test/netcable.py 5597 & c=$!
timeout "${SECS:-120}" qemu-system-aarch64 -M raspi3b -cpu cortex-a72 -accel tcg,thread=multi -kernel kernel8.img \
    -append "logdev=ttyS1 loglevel=4 rigtrial=1" ${SD:+-drive file=$SD,if=sd,format=raw} -serial stdio -serial tcp:127.0.0.1:5597,server=on,wait=off -display none > "$t/log.txt" 2>&1 || true
kill $c 2>/dev/null || true
