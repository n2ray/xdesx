#!/bin/bash
set -eu
: "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME}" "${CYPORT:?Set CYPORT to checkout 5fc19ef6381ac4db72797f8b06249dcf9f3b5575}"
out=${1:?output directory}
mkdir -p "$out"
root=$(cd "$(dirname "$0")" && pwd)
rt="$CYPORT/runtime"
bin=$(find "$ANDROID_NDK_HOME/toolchains/llvm/prebuilt" -name aarch64-linux-android34-clang++ | head -1)
sources=("$rt"/loader/*.cpp "$rt"/core/{logger,device_info}.cpp "$rt"/objc/objc_runtime.cpp "$rt"/darwin/darwin_*.cpp)
objs=()
for src in "${sources[@]}" "$root"/host.cpp; do
 obj="$out/$(basename "$src" .cpp).o"
 if [[ ! -e "$obj" || "$src" -nt "$obj" ]]; then
   "$bin" -std=c++20 -O1 -g -I"$rt" -ffunction-sections -fdata-sections -c "$src" -o "$obj"
 fi
 objs+=("$obj")
done
"$bin" -Wl,--gc-sections -static-libstdc++ "${objs[@]}" -llog -ldl -o "$out/libpuzzles_host.so"
