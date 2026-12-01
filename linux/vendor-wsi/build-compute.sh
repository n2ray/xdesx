#!/bin/sh
# Build the optional compiler workaround on ARM64, against the Ubuntu guest ABI.
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
dest=$(realpath -m "$1")
mkdir -p "$dest"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mirror=https://ports.ubuntu.com/ubuntu-ports/pool/universe/s/spirv-tools
fetch() {
  curl -fsSL --retry 3 "$mirror/$1" -o pkg.deb
  echo "$2  pkg.deb" | sha256sum -c -
  dpkg-deb -x pkg.deb tools
}
fetch spirv-tools-dev_2026.1-1_arm64.deb d1884509c868ee0650c26cb29535df67a14a87c6c00ad8b853d4a788cffed31a
fetch spirv-tools-headers_2026.1-1_all.deb e22e05403cb549d77ac17aca65716db919835ca3e052f6cf09e3cebefc1e65e2
c++ -std=c++17 -O2 -fPIC -shared -Wl,--exclude-libs,ALL,-z,defs \
    -Itools/usr/include "$src/compute-fix/compute-fix.cpp" \
    -Ltools/usr/lib/aarch64-linux-gnu -lSPIRV-Tools-opt -lSPIRV-Tools -pthread \
    -o "$dest/libxdesx-compute-fix.so"
strip --strip-unneeded "$dest/libxdesx-compute-fix.so"
cp tools/usr/share/doc/spirv-tools-dev/copyright "$dest/LICENSE.spirv-tools"
cat /usr/share/common-licenses/Apache-2.0 >> "$dest/LICENSE.spirv-tools"
