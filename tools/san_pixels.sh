#!/bin/sh
# Build and run dd2d9's pure CPU pixel conversion, blitter, and FourCC codecs natively on Linux
# under AddressSanitizer + UndefinedBehaviorSanitizer.
set -e
cd "$(dirname "$0")/.."

HOST_CXX="${HOST_CXX:-c++}"
OUT="build/san-pixels"
mkdir -p "$OUT"
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0:abort_on_error=1}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"

echo "HOST_CXX = $HOST_CXX ($(command -v "$HOST_CXX" || true))"
$HOST_CXX -std=c++17 -O1 -g -fno-omit-frame-pointer -msse2 -mfpmath=sse -ffp-contract=off \
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DDD2D9_HOST_TEST -I tests/host_win32 -I src \
    tests/san_pixels.cpp src/format.cpp src/convert.cpp src/blitcore.cpp src/fourcc.cpp \
    -o "$OUT/san_pixels"
"$OUT/san_pixels"
