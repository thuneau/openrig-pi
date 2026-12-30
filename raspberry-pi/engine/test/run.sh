#!/bin/sh
# Usage: run.sh [capture.nam]
# Builds the engine for the Pi 4's CPU and runs engine_test.c under qemu-aarch64 (about a minute).
set -eu
dir=$(cd "$(dirname "$0")" && pwd); eng=$(cd "$dir/.." && pwd)
out=${TMPDIR:-/tmp}/openrig-pi-engine-test; mkdir -p "$out"; p=${PREFIX64:-aarch64-linux-gnu-}
printf 'all: $(ENGINE_OUT)/librigengine.a\ninclude $(ENGINE)/engine.mk\n' > "$out/Makefile"
make -s -j"$(nproc)" -B -f "$out/Makefile" ENGINE="$eng" ENGINE_CC="${p}gcc" ENGINE_AR="${p}ar" ENGINE_OUT="$out/o" \
    ENGINE_EXTRA=-DPI_USER_TEST CAPTURE="${1:-}" all >/dev/null
inc="-I$eng/include -I$eng -I$eng/../../tonex-one/nam-a2/fw -DOPENRIG_PI=1 -DDSP_BLOCK_SIZE=24 -DNAM_A2LITE_MAX_BUFFER_SIZE=48 -DNAM_A2FULL_MAX_BUFFER_SIZE=48"
"${p}gcc" -O2 -static -no-pie $inc -o "$out/engine_test" "$dir/engine_test.c" "$out/o/librigengine.a" -lm
ref=$eng/deps/tone3000-embedded/reference
"${p}gcc" -O2 -static -no-pie $inc "-DA2_REF=\"$ref/a2_reference.h\"" -o "$out/nam_test" "$dir/nam_test.c" "$ref/a2_reference.c" "$out/o/librigengine.a" -lm
qemu-aarch64 -cpu cortex-a72 "$out/nam_test"
"${p}gcc" -O2 -static -no-pie -pthread -Wl,--wrap=board_cycles $inc -o "$out/par_test" "$dir/par_test.c" "$out/o/librigengine.a" -lm
"${p}gcc" -O2 -static -no-pie -pthread $inc -o "$out/lush_test" "$dir/lush_test.c" "$out/o/librigengine.a" -lm && qemu-aarch64 -cpu cortex-a72 "$out/lush_test"
"${p}gcc" -O2 -static -no-pie -pthread $inc -o "$out/effects_test" "$dir/effects_test.c" "$out/o/librigengine.a" -lm && qemu-aarch64 -cpu cortex-a72 "$out/effects_test"
"${p}gcc" -O2 -static -no-pie -pthread $inc -o "$out/ped_test" "$dir/ped_test.c" "$out/o/librigengine.a" -lm && qemu-aarch64 -cpu cortex-a72 "$out/ped_test"
"${p}gcc" -O2 -static -no-pie -pthread $inc -o "$out/sweep_test" "$dir/sweep_test.c" "$out/o/librigengine.a" -lm && qemu-aarch64 -cpu cortex-a72 "$out/sweep_test"
"${p}gcc" -O2 -static -no-pie -pthread $inc -o "$out/irfx_test" "$dir/irfx_test.c" "$out/o/librigengine.a" -lm && qemu-aarch64 -cpu cortex-a72 "$out/irfx_test"
"${p}gcc" -O3 -ffast-math -mcpu=cortex-a72 -static -no-pie -pthread $inc -o "$out/ir_test" "$dir/ir_test.c" -lm && qemu-aarch64 -cpu cortex-a72 "$out/ir_test"
python3 "$dir/../../effects/build.py" "$dir/../../effects/phaser.c" "$out/phaser.rfx" >/dev/null && "${p}gcc" -O3 -ffast-math -mcpu=cortex-a72 -I"$eng" -c -o "$out/phaser.o" "$dir/../../effects/phaser.c"
"${p}gcc" -O2 -static -no-pie -pthread $inc -o "$out/fxload_test" "$dir/fxload_test.c" "$out/phaser.o" "$out/o/librigengine.a" -lm && qemu-aarch64 -cpu cortex-a72 "$out/fxload_test" "$out/phaser.rfx"
"${p}gcc" -O3 -ffast-math -mcpu=cortex-a72 -I"$eng" -c -o "$out/rotary.o" "$dir/../../effects/rotary.c" && "${p}gcc" -O2 -static -no-pie -pthread $inc -o "$out/switch_test" "$dir/switch_test.c" "$out/rotary.o" "$out/o/librigengine.a" -lm && qemu-aarch64 -cpu cortex-a72 "$out/switch_test" 2
for n in 0 1; do qemu-aarch64 -cpu cortex-a72 "$out/par_test" $n "$out/par$n.raw"; done
cmp "$out/par0.raw" "$out/par1.raw" && echo "par_test: two cores give the same samples as one"
${HOSTCC:-gcc} -O2 -I"$eng" -I"$eng/../../tonex-one/nam-a2/fw" -o "$out/store_test" "$dir/store_test.c" "$eng/pi_store.c" && "$out/store_test"
${HOSTCC:-gcc} -O2 -fsanitize=address,undefined -I"$eng" -I"$eng/include" -I"$eng/../../tonex-one/nam-a2/fw" -o "$out/riff_test" "$dir/riff_test.c" "$eng/pi_riff.c" -lm && ASAN_OPTIONS=detect_leaks=0 "$out/riff_test"
sed -n '/^+++ b\/include\/circle\/usb\/usbaudioselect.h/,/^diff/p' "$eng/../usb/circle.patch" | sed -n 's/^+\([^+]\|$\)/\1/p' > "$out/usbaudioselect.h"
${HOSTCXX:-g++} -O1 -g -fsanitize=address,undefined -I"$out" -o "$out/usb_test" "$dir/usb_test.cpp" && "$out/usb_test"
${HOSTCXX:-g++} -O1 -g -fsanitize=address,undefined -o "$out/audio_test" "$dir/audio_test.cpp" && "$out/audio_test"
exec qemu-aarch64 -cpu cortex-a72 "$out/engine_test"
