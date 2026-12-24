#!/bin/sh
# Builds the engine for the Pi 4's CPU and runs engine_test.c under qemu-aarch64 (about a minute).
set -eu
dir=$(cd "$(dirname "$0")" && pwd); eng=$(cd "$dir/.." && pwd)
out=${TMPDIR:-/tmp}/openrig-pi-engine-test; mkdir -p "$out"; p=${PREFIX64:-aarch64-linux-gnu-}
printf 'all: $(ENGINE_OUT)/librigengine.a\ninclude $(ENGINE)/engine.mk\n' > "$out/Makefile"
make -s -j"$(nproc)" -f "$out/Makefile" ENGINE="$eng" ENGINE_CC="${p}gcc" ENGINE_AR="${p}ar" ENGINE_OUT="$out/o" \
    ENGINE_EXTRA=-DPI_USER_TEST all >/dev/null
"${p}gcc" -O2 -static -no-pie -I"$eng" -o "$out/engine_test" "$dir/engine_test.c" "$out/o/librigengine.a" -lm
exec qemu-aarch64 -cpu cortex-a72 "$out/engine_test" "$@"
