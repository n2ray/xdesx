#!/bin/sh
# XDesk's hardware video decoding, built into an xdesk-core package tree: build.sh PACKAGE_ROOT
#
# Three DSOs, all for every program in the system rather than for one:
#   usr/lib/xdesk/libdrm/libdrm.so.2            libdrm that knows the phone's GPU node (libdrm-compat.c); the
#                                               directory is named first in /etc/ld.so.conf.d/00-xdesk-hwvideo.conf
#   usr/lib/aarch64-linux-gnu/dri/*_drv_video.so the VA-API driver libva finds with no configuration (va-facade.cc),
#                                               under the two names it asks for: termuxva and kgsl
#   usr/lib/xdesk/hwvideo/va-facade.so          the same facade, out of libva's directory: its postinst puts it back
#                                               there when something else replaced it
#   usr/lib/xdesk/hwvideo/libxdesk-ahbfd.so     the fd -> AHardwareBuffer table (xdesk-ahbfd.c): the VA bridge fills it,
#                                               zink reads it, and neither can be a static because a session maps two
#                                               libgallium copies.  Loaded by absolute path from both, so this path is
#                                               the ABI (linux/chrome-zink/external-video/zink-ahb-import.patch).
#   usr/include/xdesk/xdesk-ahbfd.h             that DSO's ABI, for a probe that has to register an AHB by hand
# Run in an arm64 Ubuntu 26.04 (build-debs.sh): needs a C and C++ compiler, libdrm-dev, libva-dev.
set -eu
src=$(dirname "$0")
root=$1
L=usr/lib/aarch64-linux-gnu

compile() { cc -std=c11 -O2 -Wall -Wextra -fPIC -shared -Wl,-z,defs -Wl,-z,relro,-z,now "$@"; }
compilexx() { c++ -std=c++17 -O2 -Wall -Wextra -fPIC -shared -Wl,-z,defs -Wl,-z,relro,-z,now "$@"; }

# The libdrm this one stands in front of, as an absolute NEEDED entry: the loader then has both, ours first in the
# search order and the distribution's own libdrm underneath it, which every function not defined here comes from (and
# which apt keeps up to date, as libdrm2). An empty stub is enough to record the path.
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
printf 'int xdesk_libdrm_forward_stub;\n' > "$work/forward.c"
compile -Wl,-soname,"/$L/libdrm.so.2" -o "$work/libforward.so" "$work/forward.c"

# libdrm's own headers: <xf86drm.h> includes <drm.h>, which Ubuntu keeps in /usr/include/libdrm (pkg-config names it)
drm_cflags=$(pkg-config --cflags libdrm 2>/dev/null) || drm_cflags=-I/usr/include/libdrm
install -d "$root/usr/lib/xdesk/libdrm"
compile $drm_cflags "$src/libdrm-compat.c" -L"$work" -Wl,--no-as-needed -lforward -ldl \
    -Wl,-soname,libdrm.so.2 -o "$root/usr/lib/xdesk/libdrm/libdrm.so.2"

# libva asks for the entry point of its own API version: __vaDriverInit_1_<minor> from its headers, not a number
# written here, which would go stale with the next Ubuntu.
va_init=$(printf '' | cc -E -dM -include va/va_version.h - 2>/dev/null |
    awk '$2 == "VA_MAJOR_VERSION" { major = $3 } $2 == "VA_MINOR_VERSION" { minor = $3 }
         END { if (major && minor) printf "__vaDriverInit_%d_%d", major, minor }')
[ -n "$va_init" ] || { echo "build.sh: no libva headers (libva-dev)" >&2; exit 1; }

install -d "$root/$L/dri"
compilexx "$src/va-facade.cc" -DXDESK_VA_INIT="$va_init" -ldl \
    -Wl,-soname,termuxva_drv_video.so -o "$root/$L/dri/termuxva_drv_video.so"
# libva names a DRM display's driver after drmGetVersion; XDesk's libdrm says "kgsl" for the phone's GPU node.
# The same file under both names: libva opens whichever its display type asks for, and nothing picks between them.
cp "$root/$L/dri/termuxva_drv_video.so" "$root/$L/dri/kgsl_drv_video.so"
# Out of libva's directory, this package's own copy of the facade: its postinst puts it back there when something else
# replaced it, and lfdevs' Mesa tarball - which xdesk-gpu unpacks over the whole system - carries a
# dri/termuxva_drv_video.so of its own (a symlink into its libgallium) that did, up to xdesk-core 16.
install -D -m 755 "$root/$L/dri/termuxva_drv_video.so" "$root/usr/lib/xdesk/hwvideo/va-facade.so"

# The fd -> AHardwareBuffer table, and the header that says what it is.  Both libgallium copies dlopen this path, so
# it is an absolute-path ABI: /usr/lib/xdesk/hwvideo/libxdesk-ahbfd.so (its own comment says why a DSO and not a static).
install -d "$root/usr/lib/xdesk/hwvideo" "$root/usr/include/xdesk"
compile -Wl,-soname,libxdesk-ahbfd.so -o "$root/usr/lib/xdesk/hwvideo/libxdesk-ahbfd.so" "$src/xdesk-ahbfd.c"
install -m 644 "$src/xdesk-ahbfd.h" "$root/usr/include/xdesk/xdesk-ahbfd.h"
echo "hwvideo: libdrm.so.2, $va_init, libxdesk-ahbfd.so"
