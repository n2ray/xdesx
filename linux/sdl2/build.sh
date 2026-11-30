#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
curl -fsSL --retry 3 https://codeload.github.com/libsdl-org/SDL/tar.gz/refs/tags/release-2.32.0 -o SDL.tar.gz
echo '745673d0649e1834fc15c20f5c93a8a80a3a26513d617e4c3acb20d69bfac13d  SDL.tar.gz' | sha256sum -c -
tar xf SDL.tar.gz
cd SDL-release-2.32.0
git apply "$src/monitor.patch"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL_TESTS=OFF -DSDL_JOYSTICK=ON -DSDL_HAPTIC=ON -DSDL_X11=ON -DSDL_WAYLAND=ON
cmake --build build --target SDL2 --parallel 3
mkdir -p "$out"
install -m 755 build/libSDL2-2.0.so.0 "$out/xdesx-sdl2.so"
strip --strip-unneeded "$out/xdesx-sdl2.so"
cc -Iinclude -Ibuild/include "$src/input-test.c" -Lbuild -Wl,-rpath,"$PWD/build" build/libSDL2-2.0.so.0 -o input-test
SDL_VIDEODRIVER=dummy ./input-test
