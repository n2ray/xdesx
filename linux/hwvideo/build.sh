#!/bin/sh
# XDesk's hardware video decoding, built into an xdesk-core package tree: build.sh PACKAGE_ROOT
#
# One DSO, for every program in the system rather than for one:
#   usr/lib/xdesk/libdrm/libdrm.so.2            libdrm that knows the phone's GPU node (libdrm-compat.c); the
#                                               directory is named first in /etc/ld.so.conf.d/00-xdesk-hwvideo.conf
#
# The fd -> AHardwareBuffer table is not one of them any more: it lives in the libgallium the VA bridge and zink are
# both in (linux/hwvideo/mesa-patches/zink-ahb-import.patch, src/util/xdesk_ahb.c), so there is no second copy of it to
# load by absolute path.
#
# The VA-API driver is not built here either, and neither is a facade around one: the phone has one Mesa, and libva's
# driver (dri/termuxva_drv_video.so, and kgsl_drv_video.so beside it) is a symlink into its libgallium - the file the
# desktop's GL is (linux/hwvideo/build-mesa.sh, mesa-filelist.txt).
# Run in an arm64 Ubuntu 26.04 (build-debs.sh): needs a C compiler and libdrm-dev.
set -eu
src=$(dirname "$0")
root=$1
L=usr/lib/aarch64-linux-gnu

compile() { cc -std=c11 -O2 -Wall -Wextra -fPIC -shared -Wl,-z,defs -Wl,-z,relro,-z,now "$@"; }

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

echo "hwvideo: libdrm.so.2"
