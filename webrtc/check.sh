#!/bin/sh
# Builds the sending side for this computer and has it make an offer. xdesk/webtest/fake-phone.js streams through it to a
# real browser: RTC=DIR/xdeskrtc node fake-phone.js stream.h265
#   sh webrtc/check.sh [DIR]
set -eu
cd "$(dirname "$0")/.."
out=${1:-$(mktemp -d)}
cmake -S webrtc/src/main/cpp -B "$out" -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build "$out" --parallel 4 --target xdeskrtc > /dev/null
for codec in h264 h265; do
    "$out/xdeskrtc" 127.0.0.1 $codec < /dev/null | grep -a 'a=candidate' | grep -q 127.0.0.1
done
echo "$out/xdeskrtc"
