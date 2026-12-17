#!/bin/sh
# Standalone Linux check: sh tools/xdesx/test-live-gpu.sh
# Requires a C compiler, pkg-config, Mesa EGL/GLES development files and llvmpipe.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -I../../lorie/src/main/cpp/lorie \
    wm/test-live-gpu.c -o "$tmp/gpu" $(pkg-config --cflags --libs egl glesv2)
EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 MESA_GLES_VERSION_OVERRIDE=2.0 timeout 30 "$tmp/gpu"
