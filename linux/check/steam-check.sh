#!/bin/bash
# Steam's must-haves on this image: run it in the desktop's own terminal or over SSH (it needs no display).
#
#   a) The install is what docs/steam.md's steps leave: the ARM64 client, the beta file, the launcher
#      command and its menu entry.
#   b) Every library the ELFs Valve ships link against resolves here. This is the check behind step 1's
#      package list: a package added to linux/steam/install-steam.sh must be one a missing soname needs,
#      and a fresh install must not be missing one. The tree is scanned as the client runs it -- the
#      libraries in steamrtarm64 and steamrtarm64/libs on the search path -- and its pressure-vessel
#      runtime and Proton are left out: each has its own /usr, complete inside itself.
#   c) The libraries Steam loads by name instead of linking (GLX for its menus and tray, libnm for the
#      network state, ibus for input methods, NSS for the browser helper's certificates, SDL2 for its
#      update window, XRandR for the outputs it draws on) are there.
#   d) The guest answers set_robust_list/get_robust_list as Linux does. Android's app policy traps both,
#      and without them steamwebhelper aborts at startup with "futex robust_list not initialized by
#      pthreads": Burrow keeps the registration and hands it back (src/robust.c).
#   e) A game does not run in Steam's own /usr any more: DroidDeck-Proton's tool manifest requires Steam
#      Linux Runtime 4.0 - Arm64, so Proton runs inside pressure-vessel, which rewrites the Vulkan ICD
#      path and the layer path. The container is asked about itself -- that the vendor session's ICD
#      manifest and the bundle's placed layer are where it says they are.
#
# NOTE lines: Steam prints "XRRGetOutputInfo() is not available" at startup even where libXrandr is
# installed and the server has RandR (it is its own wrapper's message, not a missing library) and falls
# back to the screen size; and Valve ships a stale av* set (the unversioned libavformat.so and friends
# of 2024) that nothing loads, superseded by the .58/.62 copies beside it.
#
# Usage: bash steam-check.sh [-v]
set -u

steam=${STEAM_DIR:-$HOME/.local/share/Steam}
verbose=0
[ "${1:-}" = -v ] && verbose=1
failures=0
notes=0

red=$(printf '\033[31m'); green=$(printf '\033[32m'); yellow=$(printf '\033[33m'); plain=$(printf '\033[0m')
if [ ! -t 1 ]; then red=; green=; yellow=; plain=; fi

pass() { echo "${green}PASS${plain} $*"; }
fail() { echo "${red}FAIL${plain} $*"; failures=$((failures + 1)); }
note() { echo "${yellow}NOTE${plain} $*"; notes=$((notes + 1)); }
# What only a human can judge: the gate's table lists it as "not verified".
manual() { echo "MANUAL $*"; }
evidence() { [ "$verbose" = 1 ] && sed -e 's/^/     /' ; return 0; }

# --- a) installed ---------------------------------------------------------------------------------
if [ -x "$steam/steamrtarm64/steam" ]; then
    pass "the ARM64 client is installed ($steam/steamrtarm64/steam)"
else
    fail "no ARM64 client at $steam/steamrtarm64/steam: run linux/steam/install-steam.sh"
fi
if [ "$(cat "$steam/package/beta" 2>/dev/null)" = publicbeta ]; then
    pass "the client is on the publicbeta branch (steam/package/beta)"
else
    note "steam/package/beta is not publicbeta; the ARM64 builds and the store are on that branch"
fi
if [ -x "$HOME/.local/bin/xdesx-steam" ] && [ -f "$HOME/.local/share/applications/xdesx-steam.desktop" ]; then
    pass "the launcher xdesx-steam and the menu entry Steam (xdesx) are there"
else
    fail "no ~/.local/bin/xdesx-steam with its menu entry: install-steam.sh writes both, so the install is incomplete"
fi

# --- b) every linked-against soname resolves ------------------------------------------------------
# ELF, 64-bit, little endian, aarch64: e_ident = 7f 'E' 'L' 'F' 2 ..., e_machine (bytes 18,19) = 0xb7, 0.
# od prints byte 0 first, so the shell's $1 is e_ident[0]: e_machine is $19, $20.
is_aarch64() {
    set -- $(od -An -tu1 -N20 "$1" 2>/dev/null)
    [ $# -ge 20 ] && [ "$1" = 127 ] && [ "$2" = 69 ] && [ "$3" = 76 ] && [ "$4" = 70 ] &&
        [ "$5" = 2 ] && [ "${19}" = 183 ] && [ "${20}" = 0 ]
}

work=$(mktemp -d "${TMPDIR:-/tmp}/xdesx-steam-check.XXXXXX")
trap 'rm -rf "$work"' EXIT
: >"$work/missing"
: >"$work/count"
: >"$work/stale"
find "$steam" -type f -size +8k \
    ! -path "*/pv-runtime/*" ! -path "*/compatibilitytools.d/*" ! -path "*/steamapps/*" ! -path "*/androidarm64/*" -print0 2>/dev/null |
    while IFS= read -r -d '' f; do
        case ${f##*/} in
        # Valve's unversioned 2024 leftovers: nothing loads them, the .58/.62 copies are the live ones
        libavcodec.so|libavfilter.so|libavformat.so|libavutil.so|libavresample.so|libswresample.so|libswscale.so)
            echo x >>"$work/stale"; continue ;;
        esac
        is_aarch64 "$f" || continue
        echo x >>"$work/count"
        # ldd the way the client runs: its own directories first on the search path
        LD_LIBRARY_PATH="$steam/steamrtarm64:$steam/steamrtarm64/libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
            ldd "$f" 2>/dev/null |
            awk -v f="${f#"$steam"/}" '$2 == "=>" && $3 == "not" { print f "\t" $1 }' >>"$work/missing"
    done

scanned=$(grep -c x "$work/count" 2>/dev/null) || scanned=0
if [ "$scanned" -lt 1 ]; then
    # Nothing scanned is not "every soname resolves": the tree was not there, or no ELF in it was aarch64.
    fail "no aarch64 ELF was scanned under $steam: the sonames Steam links against were not checked ($(find "$steam" -type f -size +8k 2>/dev/null | wc -l) files there)"
elif [ ! -s "$work/missing" ]; then
    pass "every soname Steam's own $scanned aarch64 ELFs link against resolves"
    [ -s "$work/stale" ] && note "Valve's stale 2024 av* leftovers are not scanned; nothing loads them"
else
    fail "libraries Steam links against are missing on this image (step 1 of docs/steam.md is incomplete):"
    sed -e 's/^/     /' "$work/missing" | sort -u | evidence
fi

# --- c) the libraries Steam loads by name ---------------------------------------------------------
if ! command -v ldconfig >/dev/null 2>&1; then
    fail "ldconfig is missing (libc-bin): the libraries Steam loads by name were not looked up"
else
    sonames=$(ldconfig -p 2>/dev/null | awk '{ print $1 }')
    absent=
    for soname in libgtk-x11-2.0.so.0 libnm.so.0 libibus-1.0.so.5 libnss3.so libnspr4.so \
        libSDL2-2.0.so.0 libopenal.so.1 libva.so.2 libXrandr.so.2; do
        printf '%s\n' "$sonames" | grep -qx "$soname" || absent="$absent $soname"
    done
    if [ -z "$absent" ]; then
        pass "the libraries Steam loads by name are there (gtk2, libnm, ibus, NSS, SDL2, OpenAL, VA-API, XRandR)"
    else
        fail "loaded by name and not installed:$absent"
    fi
fi

# --- d) the guest's robust list ABI --------------------------------------------------------------
if ! command -v python3 >/dev/null 2>&1; then
    fail "python3 is missing (xdesx-core's Depends carries it): the robust-list ABI was not asked"
    robust=
else
    robust=$(python3 - <<'PY' 2>&1
import ctypes, os, sys
libc = ctypes.CDLL(None, use_errno=True)
class Head(ctypes.Structure):
    _fields_ = [("next", ctypes.c_void_p), ("futex_offset", ctypes.c_long), ("pending", ctypes.c_void_p)]
head = Head()
head.next = ctypes.addressof(head)
if libc.syscall(99, ctypes.byref(head), ctypes.sizeof(head)):
    sys.exit("set_robust_list refused: %s" % os.strerror(ctypes.get_errno()))
got, size = ctypes.c_void_p(), ctypes.c_size_t()
if libc.syscall(100, 0, ctypes.byref(got), ctypes.byref(size)):
    sys.exit("get_robust_list refused: %s" % os.strerror(ctypes.get_errno()))
if got.value != ctypes.addressof(head) or size.value != ctypes.sizeof(head):
    sys.exit("get_robust_list answered head=%s len=%s, registered %s/%s"
             % (hex(got.value or 0), size.value, hex(ctypes.addressof(head)), ctypes.sizeof(head)))
print("ok")
PY
)
    if [ "$robust" = ok ]; then
        pass "set_robust_list/get_robust_list answer as Linux does (Burrow keeps the registration)"
    else
        fail "the guest's robust list is refused ($robust): steamwebhelper aborts at startup"
    fi
fi

# --- e) the container a game runs in --------------------------------------------------------------
runtime=$steam/steamapps/common/SteamLinuxRuntime_4-arm64
if [ ! -x "$runtime/_v2-entry-point" ]; then
    note "Steam Linux Runtime 4.0 - Arm64 is not installed: Proton asks for it on the first launch of a game"
elif [ -z "${XDESX_GPU_DIR:-}" ]; then
    note "no vendor session in this shell: the container's vendor stack is asked in a vendor-session terminal"
else
    inside=$(
        STEAM_COMPAT_CLIENT_INSTALL_PATH=$steam STEAM_COMPAT_DATA_PATH=$steam/steamapps/compatdata \
        timeout -k 5 120 "$runtime/_v2-entry-point" --verb=waitforexitandrun -- /bin/sh -c '
            case ${VK_DRIVER_FILES:-} in
                /usr/lib/pressure-vessel/overrides/*) ;;
                *) echo "the container was given no ICD of its own: ${VK_DRIVER_FILES:-none}"; exit 0 ;;
            esac
            [ -r "$VK_DRIVER_FILES" ] || { echo "its ICD manifest is not readable"; exit 0; }
            [ -r "${XDESX_GPU_DIR:-/nonexistent}/placed/xdesx-wine-placed.json" ] ||
                { echo "the bundle placed layer is not visible in it"; exit 0; }
            echo ok
        ' 2>/dev/null | tail -1
    )
    if [ "$inside" = ok ]; then
        pass "in the container a game runs in, the vendor ICD and the bundle's placed layer are both reachable"
    else
        fail "the container Steam starts a game in cannot see the vendor stack (${inside:-no answer from it})"
    fi
fi

# --- NOTEs that need a display ---------------------------------------------------------------------
if [ -n "${DISPLAY:-}" ] && command -v xdpyinfo >/dev/null 2>&1; then
    if xdpyinfo 2>/dev/null | grep -q "^ *RANDR"; then
        pass "the X server has the RandR extension"
    else
        note "the X server has no RANDR extension: Steam falls back to the screen size for its output list"
    fi
else
    note "no display in this shell: the RandR question is asked in the desktop terminal"
fi

manual steam/game "a game runs: log in, install one library game, play a minute, exit, and Steam's tray and menus draw"
manual steam/dialogs "Steam's update window and its first-run dialogs open on the desktop (a human)"

echo
if [ "$failures" -eq 0 ]; then
    echo "PASS - Steam's must-haves hold ($notes note(s))."
    exit 0
fi
echo "FAIL - $failures of Steam's must-haves do not hold."
exit 1
