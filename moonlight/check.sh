#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cmake -S moonlight/src/main/cpp -B "$out" -DCMAKE_BUILD_TYPE=Release
cmake --build "$out" --parallel 4
MOONLIGHT_NATIVE="$out" sh receiver/check/run.sh
