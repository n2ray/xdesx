#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
T="$PWD/tools/xdesx/test-graphics"
J="$PWD/lorie-app/src/main/java/com/termux/x11"
L="$PWD/lorie/src/main/cpp/lorie"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sh -n lorie-app/src/main/assets/xdesx/session.sh
cd "$tmp"
for file in "$T"/test-*.c "$T"/../wm/test-live-{scene,pipeline}.c; do
  /usr/bin/clang -I"$L" -std=gnu11 -Wall -Wextra -Werror -Wno-return-type -pthread -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer "$file" -o test
  UBSAN_OPTIONS=halt_on_error=1 ./test
done
javac -d . "$J"/{DesktopExperiment,KeySequence}.java "$T/KeySequenceTest.java"
java -ea com.termux.x11.KeySequenceTest
python3 -B "$T/test-session.py"
