#!/bin/bash
# Build drm-refresh for aarch64 (WSL, root). Output: build/r36s-tools/drm-refresh
set -e
S=${SYSROOT:-${DYNA_R36S_SYSROOT:-/root/ort2-arm64-sysroot}}
GCC=$(ls -d "$S"/usr/lib/gcc/aarch64-linux-gnu/* | sort -V | tail -1)
cd "$(dirname "$0")"
mkdir -p ../../build/r36s-tools
clang-20 --target=aarch64-linux-gnu --sysroot="$S" --gcc-install-dir="$GCC" -mcpu=cortex-a35 -O2 -Wall \
  -fuse-ld=lld -static-libgcc -o ../../build/r36s-tools/drm-refresh drm-refresh.c
llvm-strip-20 ../../build/r36s-tools/drm-refresh
file ../../build/r36s-tools/drm-refresh; sha256sum ../../build/r36s-tools/drm-refresh
