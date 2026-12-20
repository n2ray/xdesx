#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 generate.py --check
java_src=../../../lorie-app/src/main/java/com/termux/x11
javac -d "$tmp" "$java_src/ClassicTheme.java" "$java_src/ThemePalette.java" ThemeCheck.java
java -cp "$tmp" com.termux.x11.ThemeCheck
cc -std=c11 -Wall -Wextra -Wno-unused-function test-theme.c $(pkg-config --cflags --libs gtk+-3.0) -o "$tmp/theme"
"$tmp/theme"
