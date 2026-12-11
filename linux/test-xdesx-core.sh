#!/bin/sh
# xdesx-core's install test, in a fresh ubuntu:26.04 (linux-apt.yml): test-xdesx-core.sh DEBS [old]
# "old" first makes the system look like an image from before the package (r1 and r2's first builds): the local
# diversion of Chrome's command with its unowned wrapper, the old preferences file, the session's profile.d file.
set -eu
export DEBIAN_FRONTEND=noninteractive
DEB=$(ls "$1"/xdesx-core_*_arm64.deb)
ok() { echo "ok: $*"; }
no() { echo "FAIL: $*" >&2; exit 1; }
# apt-get, retried: Ubuntu's mirror rotates a package (libheif, twice in one day here), and for a moment the index that
# names it and the pool that serves it disagree - a 404 that is the mirror's race, not a failure of anything here. The
# indexes are refreshed between attempts; the third failure is a failure.
apt_get() {
    n=0
    until apt-get "$@"; do
        n=$((n + 1))
        [ "$n" -lt 3 ] || no "apt-get $* (3 attempts)"
        echo "retry $n: apt-get update, then apt-get $*" >&2
        sleep 5
        apt-get update -q || sleep 10
    done
}
apt_update() {  # apt-get update -q, everything it says into $1, retried the same way (the warnings are checked below)
    n=0
    until apt-get update -q >"$1" 2>&1; do
        n=$((n + 1))
        [ "$n" -lt 3 ] || { cat "$1" >&2; no "apt-get update (3 attempts)"; }
        echo "retry $n: apt-get update" >&2
        sleep 5
    done
}
apt_update /tmp/upd
mesa_published() { sed -n 's/^MESA_SHA=\([^ #]*\).*/\1/p' /usr/lib/xdesx/xdesx-gpu | grep -qxE '[0-9a-f]{64}'; }
if [ "${2:-}" = old ]; then
    dpkg-divert --local --rename --add --divert /usr/bin/google-chrome-stable.real /usr/bin/google-chrome-stable
    printf '#!/bin/sh\necho old wrapper\n' > /usr/bin/google-chrome-stable; chmod 755 /usr/bin/google-chrome-stable
    printf 'Package: snapd\nPin: release a=*\nPin-Priority: -10\n' > /etc/apt/preferences.d/xdesx-no-snap
    echo 'export PULSE_SERVER=unix:/tmp/xdesx-pulse' > /etc/profile.d/xdesx-pulse.sh
    printf 'APT::Sandbox::User "root";\n' > /etc/apt/apt.conf.d/99xdesx
    # The phone's Ubuntu had libllvm21 and not the libLLVM.so.22.1 that xdesx's libgallium NEEDs: every GL client
    # failed ("couldn't get an RGB, Double-buffered visual") until libllvm22 was installed by hand, because the Mesa
    # tarball is not a package and nothing else brought it in. This run starts from that image - whatever the test
    # container came with goes - so what brings it back is xdesx-core's Depends, and the checks below say whether it did.
    apt_get purge -y -q libllvm22 >/dev/null 2>&1 || true
    [ -z "$(ldconfig -p | grep 'libLLVM\.so\.22' || true)" ] && ok "old image: no libLLVM.so.22" || no "libLLVM.so.22 is still installed after purging libllvm22"
fi
apt_get install -y -q -o Dpkg::Options::=--force-confdef -o Dpkg::Options::=--force-confold "$DEB"
# What the published Mesa tarball links against, from the package that has to bring it (the one that was missing on the
# phone; the list is linux/hwvideo/mesa-needs-packages.sh's, and linux-apt.yml's packages job keeps it next to this)
[ -n "$(ldconfig -p | grep 'libLLVM\.so\.22\.' || true)" ] &&
    ok "libLLVM.so.22 (what libgallium needs) came with the package" ||
    no "libLLVM.so.22 is not installed: a system that unpacks the Mesa tarball cannot load it"

getent passwd xdesx | grep -q ':1000:' && ok "user xdesx is 1000" || no "user xdesx"
for g in sudo audio video; do id -nG xdesx | tr ' ' '\n' | grep -qx $g || no "xdesx not in $g"; done; ok "groups"
# A system from before 1.0.0 has xdesk-core: these three fields are what replaces it in one step, and dpkg refuses the
# install without them (a name change is a different package, not an upgrade)
dpkg-query -W -f='${Provides} ${Replaces} ${Conflicts}' xdesx-core | grep -q 'xdesk-core' &&
    ok "xdesx-core provides, replaces and conflicts with xdesk-core" || no "xdesx-core does not take over from xdesk-core"
[ -d /home/xdesx ] && ok "home" || no "home"
# The migration a system from before 1.0.0 needs has nothing left to do here (postinst ran it over the image's ubuntu
# user), and a second run says so instead of changing something: --dry-run changes nothing by definition, so its own
# output is the assertion.
[ "$(sh /usr/lib/xdesx/migrate --dry-run)" = "xdesx-migrate: nothing to do: this system is already xdesx's" ] &&
    ok "the migration has nothing to do on a system xdesx-core installed" ||
    no "the migration would still change this system: $(sh /usr/lib/xdesx/migrate --dry-run 2>&1)"
[ "$(readlink -f /usr/bin/sudo)" = /usr/lib/xdesx/sudo ] && ok "sudo alternative" || no "sudo is $(readlink -f /usr/bin/sudo)"
dpkg-query -W pipewire wireplumber pipewire-pulse pipewire-v4l2 >/dev/null && ok "PipeWire" || no "PipeWire not installed"
command -v python3 >/dev/null && ok "python3 (xdesx-run)" || no "python3 not installed"
command -v gsettings >/dev/null && ok "gsettings" || no "gsettings not installed"
command -v xfce4-terminal >/dev/null && ok "xfce4-terminal" || no "xfce4-terminal not installed"
# sudo from the user with all ids the user's (as xdesx-asuser leaves them), through the set-user-ID setpriv copy
[ "$(stat -c %a:%U /usr/lib/xdesx/setpriv-root)" = 4755:root ] && ok "setpriv-root" || no "setpriv-root: $(stat -c %a:%U /usr/lib/xdesx/setpriv-root)"
asx() { setpriv --reuid=xdesx --regid=xdesx --init-groups env USER=xdesx HOME=/home/xdesx PATH=/usr/bin:/bin "$@"; }
[ "$(asx sudo id -u)" = 0 ] && [ "$(asx sudo id -G)" = 0 ] && ok "sudo: root" || no "sudo: $(asx sudo id 2>&1)"
[ "$(asx sudo sh -c 'echo $SUDO_USER:$SUDO_UID:$HOME')" = xdesx:1000:/root ] && ok "sudo: SUDO_USER, HOME" || no "sudo env: $(asx sudo env 2>&1)"
[ "$(asx sudo -u xdesx id -u):$(asx sudo -i pwd)" = 1000:/root ] && ok "sudo -u, -i" || no "sudo -u/-i"
[ "$(dpkg-divert --listpackage /usr/bin/google-chrome-stable)" = xdesx-core ] && ok "chrome diversion" || no "chrome diversion"
# Chrome needs one flag (no user namespaces in the container) and nothing else: the GPU and video are the system's
grep -qx 'CHROME_FLAGS=--no-sandbox' /usr/bin/google-chrome-stable && ok "chrome wrapper: --no-sandbox" || no "chrome wrapper: $(sed -n 's/^CHROME_FLAGS=//p' /usr/bin/google-chrome-stable)"
[ ! -e /usr/lib/xdesx/chrome-zink.sh ] && [ ! -e /usr/lib/xdesx/chrome-zink ] && ok "no Chrome-only video scripts" || no "chrome-zink left behind"

# Hardware video decoding, for every program (linux/hwvideo): a libdrm that knows the phone's GPU node first in the
# loader's search order, and libva's driver - which is the system Mesa's own libgallium, the file the desktop draws with
L=/usr/lib/aarch64-linux-gnu
[ -r /usr/lib/xdesx/libdrm/libdrm.so.2 ] || no "missing /usr/lib/xdesx/libdrm/libdrm.so.2"
# There is one Mesa, so this package carries no VA-API driver of its own any more: up to version 26 it built a facade
# (linux/hwvideo/va-facade.cc) around the GPU bundle's libgallium, which existed because the decoder and the GL driver
# were two builds. They are one file now, and libva's two names in its own directory are symlinks into it.
[ ! -e /usr/lib/xdesx/hwvideo/va-facade.so ] && ok "no VA facade (the driver is the system Mesa)" || no "va-facade.so is still in the package"
[ "$(ldconfig -p | awk '/libdrm\.so\.2 /{print $NF; exit}')" = /usr/lib/xdesx/libdrm/libdrm.so.2 ] &&
    ok "xdesx-libdrm first in the search order" || no "libdrm: $(ldconfig -p | grep 'libdrm\.so\.2 ' | head -2)"
# It stands in front of the distribution's libdrm by an absolute NEEDED entry, so that one has to come with this package
# (a fresh Ubuntu has no libdrm2) and has to be there: of the two, the one that can be given up is ours
dpkg-query -W -f='${Depends}' xdesx-core | tr ',' '\n' | grep -qE '^ *libdrm2 *($|\()' &&
    ok "Depends: libdrm2" || no "libdrm2 is not a dependency: $(dpkg-query -W -f='${Depends}' xdesx-core)"
ldd /usr/lib/xdesx/libdrm/libdrm.so.2 | grep -q '/usr/lib/aarch64-linux-gnu/libdrm\.so\.2 (' &&
    ok "xdesx-libdrm forwards to the distribution's" ||
    no "xdesx-libdrm does not find /usr/lib/aarch64-linux-gnu/libdrm.so.2: $(ldd /usr/lib/xdesx/libdrm/libdrm.so.2 2>&1)"
# Nothing configured and nothing preloaded: the node libdrm offers is the one Chrome's VA-API discovery accepts (a PCI
# render node), which only xdesx-libdrm answers for a character device without a DRM subsystem. /dev/null's numbers
# stand in for the phone's GPU node: what matters is that the node can be opened and that its name is not a DRM node's.
# A guest that presents a render node of its own (Burrow does, from the app's tree) is the other case, and there the
# overlay has to stay out of the way - no second, ID-less device beside the guest's - so that is what is asserted.
mknod /dev/kgsl-3d0 c 1 3 && chmod 666 /dev/kgsl-3d0
python3 - <<'PY' && ok "libdrm: /dev/kgsl-3d0 is a PCI render node, or the guest's own node is left alone" || no "libdrm does not know /dev/kgsl-3d0"
import ctypes
import os
import stat
# The overlay's own test for "the guest presents a render node" (libdrm's drmNodeIsDRM): a character device whose
# /sys/dev/char/MAJ:MIN has a device/drm directory.
present = False
if os.path.exists("/dev/dri/renderD128"):
    st = os.stat("/dev/dri/renderD128")
    present = stat.S_ISCHR(st.st_mode) and os.path.isdir(
        "/sys/dev/char/%d:%d/device/drm" % (os.major(st.st_rdev), os.minor(st.st_rdev)))
drm = ctypes.CDLL("libdrm.so.2")
class Device(ctypes.Structure):
    _fields_ = [("nodes", ctypes.POINTER(ctypes.c_char_p)), ("available_nodes", ctypes.c_int),
                ("bustype", ctypes.c_int), ("businfo", ctypes.c_void_p), ("deviceinfo", ctypes.c_void_p)]
drm.drmGetDevices2.restype = ctypes.c_int
drm.drmGetDevices2.argtypes = [ctypes.c_uint32, ctypes.POINTER(ctypes.POINTER(Device)), ctypes.c_int]
drm.drmFreeDevices.argtypes = [ctypes.POINTER(ctypes.POINTER(Device)), ctypes.c_int]
devices = (ctypes.POINTER(Device) * 8)()
count = drm.drmGetDevices2(0, devices, 8)
assert count >= 0, "drmGetDevices2: %d" % count
# Read what is needed before drmFreeDevices: the structures are libdrm's memory
found = [d.contents.bustype for d in devices[:count] if d and d.contents.nodes[2] == b"/dev/kgsl-3d0"]
drm.drmFreeDevices(devices, count)
if present:
    assert not found, "the guest's own render node is there; the overlay must add none, got %r" % (found,)
else:
    assert found, "not among %d device(s)" % count
    assert found[0] == 0, "bustype %d" % found[0]   # DRM_BUS_PCI
PY
# And libva with nothing in its environment at all: the node's name (drmGetVersion, "kgsl") is the driver it looks for,
# and the system Mesa's tarball is where that name is (dri/kgsl_drv_video.so, a symlink to its termuxva, both into the
# one libgallium). Where the tarball is not published yet, nothing installs it, and that is the only failure here.
apt_get install -y -q --no-install-recommends vainfo >/dev/null
unset LIBVA_DRIVER_NAME LIBVA_DRIVERS_PATH
vainfo --display drm --device /dev/kgsl-3d0 >/tmp/vainfo 2>&1 || true
if [ -e "$L/dri/kgsl_drv_video.so" ]; then
    ok "kgsl_drv_video.so (libva's name for the node's driver)"
elif mesa_published; then
    no "no kgsl_drv_video.so: the Mesa tarball does not carry libva's name for the node"
else
    echo "skip: kgsl_drv_video.so comes with the Mesa tarball, which is not published yet (MESA_SHA PENDING)"
fi
rm -f /dev/kgsl-3d0
[ ! -e /etc/apt/preferences.d/xdesx-no-snap ] && ok "old preferences gone" || no "old preferences"
grep -q packages.mozilla.org /etc/apt/sources.list.d/mozilla.list && grep -q dl.google.com /etc/apt/sources.list.d/google-chrome.list && ok "browser sources" || no "browser sources"
grep -qs 'directory = \*' /etc/gitconfig && ok "git safe.directory" || no "gitconfig"
# (xdesx's own repository aside: this tests a build that may not be published yet)
apt_update /tmp/upd; ! grep '^[EW]:' /tmp/upd | grep -qv n2ray.github.io && ok "apt update clean" || no "apt update warns"
apt-cache policy snapd | grep -q 'Candidate: (none)' && ok "no snapd" || no "snapd installable"

# The trigger: xfwm4's defaults get vblank off however xfwm4 comes (a full image installs Ubuntu's: the phone's window
# manager is the app's own, tools/xdesx/xfwm); then the packaged sudos stay below ours
apt_get install -y -q --no-install-recommends xfwm4
grep -qx 'vblank_mode=off' /usr/share/xfwm4/defaults && ok "xfwm4 vblank off (trigger)" || no "vblank: $(grep vblank /usr/share/xfwm4/defaults)"
apt_get install -y -q --allow-downgrades --no-install-recommends sudo-rs sudo
[ "$(readlink -f /usr/bin/sudo)" = /usr/lib/xdesx/sudo ] && ok "sudo still ours" || no "sudo is $(readlink -f /usr/bin/sudo)"
for f in xfce4-power-manager light-locker xscreensaver blueman; do [ ! -e /etc/xdg/autostart/$f.desktop ] || no "autostart $f"; done
apt_get install -y -q --reinstall util-linux
[ "$(stat -c %a /usr/lib/xdesx/setpriv-root)" = 4755 ] && cmp -s /usr/bin/setpriv /usr/lib/xdesx/setpriv-root && [ "$(asx sudo id -u)" = 0 ] && ok "setpriv-root after util-linux (trigger)" || no "setpriv-root after util-linux"

# The GPU: xdesx's Mesa (lfdevs' source, options and layout, this tree's patch series) over Ubuntu's as soon as Ubuntu's
# Mesa comes, pinned, and back after a reinstall of Ubuntu's - and its VA-API names in libva's directory pointing at the
# same libgallium the desktop draws with, which is the one-Mesa invariant (linux/hwvideo/build-mesa.sh). Until the
# tarball is published (xdesx-gpu's MESA_SHA is PENDING: linux/hwvideo/README.md, "The one Mesa") a run installs no Mesa
# and leaves what is there, so the checks that need it are skipped and the rest (the pin, the names) still run.
apt_get install -y -q --no-install-recommends libgl1-mesa-dri libglx-mesa0 libegl-mesa0 libgbm1 mesa-vulkan-drivers
kgsl() { grep -aq /dev/kgsl-3d0 /usr/lib/aarch64-linux-gnu/libvulkan_freedreno.so; }
if mesa_published; then
    kgsl && ok "xdesx's Turnip (KGSL) over Ubuntu's" || no "Turnip is Ubuntu's"
else
    echo "skip: xdesx's Turnip for KGSL: its Mesa is not published yet (MESA_SHA PENDING)"
fi
[ -e /usr/lib/aarch64-linux-gnu/dri/kgsl_dri.so ] && ok "kgsl_dri" || no "kgsl_dri missing"
# The one Mesa: libva's driver and the desktop's GL driver are one file. Both names libva can ask for resolve to the
# tarball's libgallium - the decoder and the renderer cannot be different builds again.
one_mesa() {
    for f in termuxva_drv_video.so kgsl_drv_video.so; do
        [ -L "$L/dri/$f" ] &&
            [ "$(readlink -f "$L/dri/$f")" = "$(readlink -f "$L/libgallium-27.0.0-devel.so")" ] || return 1
    done
}
if mesa_published; then
    one_mesa && ok "libva's driver is the GL driver (one libgallium)" ||
        no "libva's names do not resolve to the system libgallium: $(ls -l "$L"/dri/termuxva_drv_video.so "$L"/dri/kgsl_drv_video.so 2>&1)"
else
    echo "skip: libva's names for the GL driver: no Mesa tarball is published (MESA_SHA PENDING)"
fi
apt-cache policy mesa-vulkan-drivers | grep -q '1001' && ok "Ubuntu's Mesa pinned" || no "not pinned: $(apt-cache policy mesa-vulkan-drivers)"
# xdesx's repository at Ubuntu's priority (12): only xdesx-gpu's Mesa file pins above it
grep -qs "o=xdesx" /etc/apt/preferences.d/xdesx && no "xdesx's repository still pinned" || ok "xdesx's repository at Ubuntu's priority"
apt_get install -y -q --reinstall mesa-vulkan-drivers libglx-mesa0
if mesa_published; then
    kgsl && ok "back over a reinstall (trigger)" || no "reinstall left Ubuntu's Turnip"
    one_mesa && ok "one Mesa after a reinstall (trigger)" || no "a reinstall split the driver from the GL stack"
fi
# And a full run of xdesx-gpu (state removed, so it unpacks its Mesa tarball again): its two names for libva come out of
# that tarball, as symlinks into its libgallium
rm -f /var/lib/xdesx/gpu
if mesa_published; then
    if /usr/lib/xdesx/xdesx-gpu >/dev/null && one_mesa; then ok "the unpacked Mesa is the GL and the VA driver"
    else no "xdesx-gpu's tarball left libva without the system's driver: $(ls -l "$L"/dri/termuxva_drv_video.so "$L"/dri/kgsl_drv_video.so 2>&1)"; fi
    /usr/lib/xdesx/xdesx-gpu | grep -q . && no "a run with nothing to do did something" || ok "nothing to do: quiet"
    # And nothing the tarball links against is missing: the failure of xdesx-core 19 was exactly this - one library the
    # tarball NEEDs and the package did not depend on - and it showed up only on a phone, as every GL client without a
    # visual. ldd answers for what the tarball carries, so a Depends left out of the list fails here.
    broken=$(for f in "$L/libgallium-27.0.0-devel.so" "$L/libvulkan_freedreno.so" "$L/libGLX_mesa.so.0" \
                       "$L/libEGL_mesa.so.0" "$L/libgbm.so.1" "$L/dri/libdril_dri.so"; do
        if [ -e "$f" ]; then ldd "$f" 2>&1 | grep 'not found' | sed "s|^|${f##*/}: |"; fi
    done; true)
    [ -z "$broken" ] && ok "the tarball's libraries load: nothing missing" || no "the tarball needs what is not installed: $broken"
else
    echo "skip: xdesx-gpu's unpack, a quiet second run, and whether what it links against is installed (MESA_SHA PENDING)"
fi

apt_get install -y -q --reinstall "$DEB" && ok "reinstall"
# The system's libdrm again, and the search order without ours: ldconfig's first libdrm.so.2 is not ours any more
apt_get remove -y -q xdesx-core
[ ! -e /etc/ld.so.conf.d/00-xdesx-hwvideo.conf ] && ok "ld.so.conf.d entry removed" || no "ld.so.conf.d entry left"
! grep -qx 'LIBVA_DRIVER_NAME=termuxva' /etc/environment && ok "environment given back" || no "/etc/environment left"
[ "$(ldconfig -p | awk '/libdrm\.so\.2 /{print $NF; exit}')" != /usr/lib/xdesx/libdrm/libdrm.so.2 ] && ok "distribution libdrm again" || no "libdrm still ours"
[ "$(dpkg-divert --listpackage /usr/bin/google-chrome-stable)" = "" ] && ok "diversion removed" || no "diversion left"
[ "$(readlink -f /usr/bin/sudo)" != /usr/lib/xdesx/sudo ] && ok "sudo given back" || no "sudo still ours"
[ ! -e /usr/lib/xdesx/setpriv-root ] && ok "setpriv-root removed" || no "setpriv-root left"
echo "all ok"
