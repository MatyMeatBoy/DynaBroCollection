#!/bin/sh
# Cross-compile DynaDiagScreen with the toolchain of armv7-focal.cmake.
set -eu
if [ "$#" -ne 1 ] || [ -z "${DYNA_GOODLUCKOS_SYSROOT:-}" ] ||
   [ -z "${DYNA_GOODLUCKOS_SDL2_INCLUDE:-}" ] || [ -z "${DYNA_GOODLUCKOS_SDL2_LIBRARY:-}" ]; then
    echo "Usage: DYNA_GOODLUCKOS_SYSROOT=.. DYNA_GOODLUCKOS_SDL2_INCLUDE=.. DYNA_GOODLUCKOS_SDL2_LIBRARY=.. $0 OUTPUT" >&2
    exit 2
fi
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
"${CC:-clang}" --target=arm-linux-gnueabihf --sysroot="$DYNA_GOODLUCKOS_SYSROOT" \
    --gcc-install-dir="$DYNA_GOODLUCKOS_SYSROOT/usr/lib/gcc/arm-linux-gnueabihf/10" \
    -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -O2 -Wall -fuse-ld=lld -Wl,--allow-shlib-undefined \
    -idirafter "$DYNA_GOODLUCKOS_SDL2_INCLUDE" \
    -o "$1" "$here/diag-screen.c" "$DYNA_GOODLUCKOS_SDL2_LIBRARY"
