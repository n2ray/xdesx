#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
build_one() (
url=$1
sha=$2
archive=$3
curl -fsSL --retry 3 "$url" -o SDL.tar.gz
echo "$sha  SDL.tar.gz" | sha256sum -c -
mkdir "$archive"
tar xf SDL.tar.gz --strip-components=1 -C "$archive"
cd "$archive"
git apply "$src/monitor.patch"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL_TESTS=OFF -DSDL_JOYSTICK=ON -DSDL_HAPTIC=ON -DSDL_X11=ON -DSDL_WAYLAND=ON
cmake --build build --target SDL2 --parallel 3
mkdir -p "$out"
install -m 755 build/libSDL2-2.0.so.0 "$out/xdesx-sdl2-$archive.so"
strip --strip-unneeded "$out/xdesx-sdl2-$archive.so"
cc -Iinclude -Ibuild/include "$src/input-test.c" -Lbuild -Wl,-rpath,"$PWD/build" build/libSDL2-2.0.so.0 -o input-test
SDL_VIDEODRIVER=dummy ./input-test
SDL_DYNAMIC_API="$out/xdesx-sdl2.so" SDL_VIDEODRIVER=dummy ./input-test
)
mkdir -p "$out"
cc -Wall -Wextra -Werror -fPIC -shared -O2 "$src/dispatch.c" -ldl -o "$out/xdesx-sdl2.so"
build_one https://codeload.github.com/libsdl-org/SDL/tar.gz/refs/tags/release-2.32.0 745673d0649e1834fc15c20f5c93a8a80a3a26513d617e4c3acb20d69bfac13d standard
build_one https://codeload.github.com/supertuxkart/SDL/tar.gz/274c21f16d7786f46699dcbbad92a61751446495 68c0492e0499f4619282452b73a49f00b285e861e242d28354f9210c3eebeb2c extended
