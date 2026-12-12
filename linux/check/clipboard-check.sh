#!/bin/bash
# xdesx clipboard acceptance: what a copy in the desktop is worth when it is long, and when it is a picture.
#
# Run in the desktop's terminal (DISPLAY=:19): the clipboard bridge lives in the X server this session started, so the
# check copies and pastes with real clients on that screen. It installs nothing, changes no setting and writes only in
# a temporary directory. One line per must-have: PASS, FAIL or NOTE; the exit code is the number of FAILs.
#
#   bash clipboard-check.sh
#
# What it asserts, and why each one is a must-have for 1.0:
#
#   a) A 2 MB text copied in an X client comes back out of the selection, byte for byte. Above one property's worth of
#      data the X protocol carries a copy in chunks (INCR): the server has to receive them (a copy made in an X client
#      is taken over by the server, see lorie/clipboard.c) and to send them (a paste is answered by the server, since
#      it owns the selection after the copy). Without it a long copy pastes as nothing at all - the audit's silent
#      empty paste.
#   b) The selection that answers is the server's, not the client that copied: its TARGETS list is the one only the
#      server offers (TIMESTAMP beside the text), and the client that copied has exited because it lost the selection.
#   c) An image copied in an X client (image/png) comes back the same bytes, and is offered as image/png - a screenshot
#      pasted into GIMP or LibreOffice, rather than a paste that reads an empty selection.
#   d) A copy is offered as what it is: an image copy refuses a UTF8_STRING paste, a text copy refuses image/png, and
#      small copies (one property, no INCR) still cross in both directions - the chunking must not have eaten the
#      ordinary case.
#
#   e) A copy made on Android is the phone's clipboard being filled by an app, which a shell inside the desktop can
#      not do: linux/check/host.sh asks it from the adb side (it sets the phone's clipboard, then pastes here). What
#      stays a human's is a copy a person makes - a long one.
set -u
pass=0 fail=0 notes=0
ok()   { printf 'PASS  %s\n' "$*"; pass=$((pass + 1)); }
bad()  { printf 'FAIL  %s\n' "$*"; fail=$((fail + 1)); }
note() { printf 'NOTE  %s\n' "$*"; notes=$((notes + 1)); }
group() { printf '\n-- %s\n' "$*"; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/xdesk-clipboard-check.XXXXXX")
# A copying xclip forks into the background and keeps the selection (and our stdout) until it loses it: if the bridge
# does not take a copy over, that child would hold all.sh's pipe open forever. Its stdio goes to /dev/null, and
# whatever is left of it goes at the end.
trap 'pkill -f "xclip .*$tmp" 2>/dev/null; rm -rf "$tmp"' EXIT

# Everything below is measured on a screen: without one there is no X server to bridge to.
if [ -z "${DISPLAY:-}" ]; then
    note "no DISPLAY: run this in the desktop's own terminal (the clipboard bridge belongs to that X server)"
    printf '\n%d passed, %d failed, %d noted\n' "$pass" "$fail" "$notes"
    exit 0
fi
if ! command -v xclip >/dev/null 2>&1; then
    bad "xclip is missing (sudo apt install xclip): the check can not copy or paste without a client"
    printf '\n%d passed, %d failed, %d noted\n' "$pass" "$fail" "$notes"
    exit "$fail"
fi
if ! xdpyinfo >/dev/null 2>&1; then
    note "the display $DISPLAY is not reachable from here: run this in the desktop's own terminal"
    printf '\n%d passed, %d failed, %d noted\n' "$pass" "$fail" "$notes"
    exit 0
fi

# A copy is taken over by the server: the client that made it is told the selection is gone and exits. Waiting for
# that is how this check knows the paste below is answered by the server, not by the client that copied.
adopted() { ! pgrep -f -- "$1" >/dev/null 2>&1; }
wait_adopted() {
    local i
    for i in $(seq 25); do
        adopted "$1" && return 0
        sleep 0.2
    done
    return 1
}
targets() { timeout 10 xclip -sel c -o -t TARGETS 2>/dev/null | tr '\n' ' '; }
# The server's TARGETS list carries TIMESTAMP; a client that owns the selection answers with its own list, which does
# not (xclip answers TARGETS and the one target it was given).
server_owns() { case $1 in *TIMESTAMP*) return 0 ;; esac; return 1; }

group "a) 2 MB of text, copied and pasted"
# 2 MB of plain ASCII lines: long enough that every implementation of INCR is used, and text a German or an English
# desktop both keep as it is.
yes 'Zeile: der schnelle braune Fuchs springt ueber den faulen Hund.' | head -c 2097152 > "$tmp/big.txt"
size=$(stat -c %s "$tmp/big.txt")
timeout 10 xclip -sel c -i "$tmp/big.txt" </dev/null >/dev/null 2>&1
if wait_adopted "$tmp/big.txt"; then
    ok "the server took the 2 MB copy over (the client that copied lost the selection and exited)"
else
    bad "the server did not take the copy over in 5 s: the paste below is answered by a client, not by the bridge"
fi
timeout 20 xclip -sel c -o > "$tmp/big.out" 2>"$tmp/big.err"
got=$(stat -c %s "$tmp/big.out" 2>/dev/null || echo 0)
if [ "$got" = "$size" ] && cmp -s "$tmp/big.txt" "$tmp/big.out"; then
    ok "2 MB text pasted back: $got bytes identical (INCR both ways)"
else
    bad "2 MB text pasted back as $got of $size bytes: $(head -1 "$tmp/big.err" 2>/dev/null)"
fi

group "b) the selection that answers is the server's"
t=$(targets)
server_owns "$t" && ok "TARGETS is the server's list ($t)" ||
    bad "TARGETS is not the server's list: $t"

# Use the same 2 MiB selection. xclip alone always acknowledges an INCR offer.
if server_owns "$t" && cmp -s "$tmp/big.txt" "$tmp/big.out"; then
    if ! gcc -O2 -Wall "$(dirname "$0")/clipboard-incr.c" -lX11 -o "$tmp/incr"; then
        bad "cannot build the INCR check (gcc and libx11-dev required)"
    elif timeout 30 "$tmp/incr"; then
        ok "INCR stops after property reuse and after an unacknowledged offer expires"
    else
        bad "INCR cancellation check failed or timed out"
    fi
fi

group "c) an image, copied and pasted"
# Random noise does not compress: the PNG is ~1.5 MB, so the image crosses in chunks as well.
cat > "$tmp/png.py" <<'PY'
import random, struct, sys, zlib
size, path = int(sys.argv[1]), sys.argv[2]
random.seed(135)
raw = b"".join(b"\x00" + bytes(random.getrandbits(8) for _ in range(size * 3)) for _ in range(size))
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
png = (b"\x89PNG\r\n\x1a\n"
       + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
       + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
open(path, "wb").write(png)
PY
python3 "$tmp/png.py" 700 "$tmp/noise.png" && python3 "$tmp/png.py" 16 "$tmp/tiny.png"
if [ -s "$tmp/noise.png" ] && [ -s "$tmp/tiny.png" ]; then
    timeout 10 xclip -sel c -t image/png -i "$tmp/noise.png" </dev/null >/dev/null 2>&1
    if wait_adopted "$tmp/noise.png"; then
        ok "the server took the $(stat -c %s "$tmp/noise.png") byte image copy over"
    else
        bad "the server did not take the image copy over in 5 s"
    fi
    t=$(targets)
    case $t in
        *image/png*) server_owns "$t" && ok "the copy is the server's and offers image/png ($t)" ||
                         bad "image/png is offered, but not by the server: $t" ;;
        *)           bad "image/png is not in TARGETS: $t" ;;
    esac
    timeout 20 xclip -sel c -o -t image/png > "$tmp/noise.out" 2>"$tmp/noise.err"
    if cmp -s "$tmp/noise.png" "$tmp/noise.out"; then
        ok "image/png pasted back: $(stat -c %s "$tmp/noise.out") bytes identical"
    else
        bad "image/png pasted back as $(stat -c %s "$tmp/noise.out" 2>/dev/null || echo 0) bytes: $(head -1 "$tmp/noise.err")"
    fi
    timeout 20 xclip -sel c -o >/dev/null 2>&1 &&
        bad "an image copy also answered a UTF8_STRING paste: text was invented for an image" ||
        ok "an image copy refuses a UTF8_STRING paste"
else
    note "the PNG test images were not written (python3 missing?): c) was not tried"
fi

group "d) a text copy is not offered as an image, and small copies still cross in one property"
printf 'xdesx clipboard, kurz.\n' > "$tmp/small.txt"
timeout 10 xclip -sel c -i "$tmp/small.txt" </dev/null >/dev/null 2>&1
wait_adopted "$tmp/small.txt" || note "the small text copy was not taken over, so the next line is not the server's answer"
timeout 20 xclip -sel c -o -t image/png >/dev/null 2>&1 &&
    bad "a text copy answered an image/png paste: an image was invented for text" ||
    ok "a text copy refuses an image/png paste"
timeout 20 xclip -sel c -o > "$tmp/small.out" 2>/dev/null
cmp -s "$tmp/small.txt" "$tmp/small.out" && ok "small text pasted back identical" ||
    bad "small text paste differs from the test copy"
if [ -s "$tmp/tiny.png" ]; then
    timeout 10 xclip -sel c -t image/png -i "$tmp/tiny.png" </dev/null >/dev/null 2>&1
    wait_adopted "$tmp/tiny.png" || bad "the server did not take a small image copy over"
    timeout 20 xclip -sel c -o -t image/png > "$tmp/tiny.out" 2>/dev/null
    cmp -s "$tmp/tiny.png" "$tmp/tiny.out" && ok "small image pasted back identical" ||
        bad "small image pasted back as $(stat -c %s "$tmp/tiny.out" 2>/dev/null || echo 0) bytes"
fi

group "e) a copy made on Android"
note "the plain text copy is asked automatically from the adb side: linux/check/host.sh sets the phone's clipboard and pastes it here (clipboard/from-android)"
note "  a long text a person copies (2 MB) in an Android app, then here:  xclip -sel c -o | wc -c    -> 2097152"
printf 'MANUAL clipboard/from-android a copy made in an Android app pastes in the desktop as text (host.sh asks a short one; the 2 MB one is a human'"'"'s)\n'
note "  optional image check: copy an image (a screenshot) on the phone, then here:  xclip -sel c -o -t image/png > /tmp/c.png    opens as a PNG"

printf '\n%d passed, %d failed, %d noted\n' "$pass" "$fail" "$notes"
exit "$fail"
