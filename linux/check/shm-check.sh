#!/bin/bash
# xdesx MIT-SHM acceptance: a client that hands the X server a SysV segment id (XShmAttach,
# xcb_shm_attach -- every Chromium pool, and WeChat's login QR arrives no other way) must get its pixels
# shared, under Burrow, where Android's kernel refuses SysV IPC and Burrow emulates it with files.
#
# Run in the desktop's terminal (DISPLAY=:19) or over SSH; it writes only in a temporary directory,
# installs nothing and changes no setting. One line per must-have: PASS, FAIL or NOTE, and the exit code
# is the number of FAILs.
#
#   bash shm-check.sh
#
# The desktop's X server is lorie, whose shmat() is libandroid-shmem (bionic has none): it must answer
# for a guest's segment by mapping the sandbox's own file of it (`XDESK_BURROW_IPC`, set by the session
# for the X server). It never asks the kernel: an app's seccomp policy kills the process that makes a
# SysV call, so an id nobody owns is refused instead.
set -u
pass=0 fail=0 notes=0
ok()   { printf 'PASS  %s\n' "$*"; pass=$((pass + 1)); }
bad()  { printf 'FAIL  %s\n' "$*"; fail=$((fail + 1)); }
note() { printf 'NOTE  %s\n' "$*"; notes=$((notes + 1)); }
group() { printf '\n-- %s\n' "$*"; }

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

group "a) the server's MIT-SHM"
# Over SSH the desktop's X socket is not reachable (its /tmp is the session's own binding): the checks
# below that need a client on the screen say so instead of failing the server for it.
display_ok=0
if [ -z "${DISPLAY:-}" ]; then
    note "no DISPLAY: a, c, d need the desktop's own terminal"
elif ! command -v xdpyinfo >/dev/null; then
    note "no xdpyinfo (x11-utils): a, c, d were not tried (the gate installs it)"
elif ! xdpyinfo >/dev/null 2>&1; then
    note "the display $DISPLAY is not reachable from here (over SSH the desktop's X socket is not bound"
    note "        into this session): a, c, d skip; the desktop's own terminal answers them"
else
    display_ok=1
    v=$(xdpyinfo -ext MIT-SHM 2>/dev/null | grep -o 'MIT-SHM version [0-9.]*' | head -1)
    case ${v#MIT-SHM version } in
        1.2*|1.[3-9]*) ok "$v: the fd form (ShmCreateSegment) is offered as well as the SysV form" ;;
        "") bad "the server does not announce MIT-SHM: no client can share an image with it" ;;
        *) note "$v: only the SysV form, which needs shmget() (the fd form needs 1.2)" ;;
    esac
fi

group "b) the sandbox's store (Burrow emulates SysV IPC with files named by the id)"
if [ ! -d /tmp/.burrow-ipc ]; then
    note "no /tmp/.burrow-ipc in this session: Burrow keeps the store at <rootfs>/tmp/.burrow-ipc, and the"
    note "        desktop session binds its own /tmp elsewhere (an SSH session's /tmp is the rootfs's);"
    note "        c) is what decides here"
    b_skip=1
fi
cat > "$tmp/store.c" <<'C'
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <unistd.h>
int main(void) {
    int id = shmget(IPC_PRIVATE, 65536, IPC_CREAT | 0600);
    if (id < 0) { printf("shmget: %s\n", strerror(errno)); return 1; }
    char *p = shmat(id, 0, 0);
    if (p == (void *) -1) { printf("shmat: %s\n", strerror(errno)); return 1; }
    for (int i = 0; i < 32; i++) p[i] = (char) (i + 1);
    char path[128], got[32] = {0};
    struct stat st;
    snprintf(path, sizeof path, "/tmp/.burrow-ipc/%d", id);
    int made = stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 65536;
    if (made) { int fd = open(path, O_RDONLY); if (fd >= 0) { read(fd, got, sizeof got); close(fd); } }
    int same = made && memcmp(got, p, sizeof got) == 0;
    shmctl(id, IPC_RMID, 0);
    snprintf(path, sizeof path, "/tmp/.burrow-ipc/r%d", id);
    int removed = stat(path, &st) == 0;
    printf("id %d, file %s, bytes %s, r<id> %s\n", id, made ? "yes" : "no", same ? "match" : "DIFFER",
           removed ? "yes" : "no");
    shmdt(p);
    return made && same && removed ? 0 : 1;
}
C
if [ "${b_skip:-0}" = 1 ]; then
    :   # a NOTE above says why it was not tried
elif command -v gcc >/dev/null; then
    if gcc -O1 -o "$tmp/store" "$tmp/store.c" 2>"$tmp/cc.log"; then
        if out=$("$tmp/store" 2>&1); then
            ok "the guest's segment is a file named by its id, and r<id> once removed ($out)"
        else
            bad "the sandbox's store is not what the X server can follow: $out"
        fi
    else
        note "the store probe does not compile: $(head -1 "$tmp/cc.log")"
    fi
else
    note "no gcc: the store probe was not built (the gate installs gcc)"
fi

group "c) a client that hands the server an id gets the pixels shared"
cat > "$tmp/xshm.c" <<'C'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#define W 200
#define H 120
static int err;
static int on_error(Display *d, XErrorEvent *e) { (void) d; err = e->error_code; return 0; }
int main(void) {
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { printf("no display\n"); return 2; }
    XSetErrorHandler(on_error);
    if (!XShmQueryExtension(dpy)) { printf("no MIT-SHM\n"); return 2; }
    Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, W, H, 0, 0, 0);
    XMapWindow(dpy, win); XSync(dpy, False);
    GC gc = XCreateGC(dpy, win, 0, NULL);
    XShmSegmentInfo si; memset(&si, 0, sizeof si);
    si.shmid = shmget(IPC_PRIVATE, (size_t) W * 4 * H, IPC_CREAT | 0600);
    if (si.shmid < 0) { printf("shmget failed\n"); return 2; }
    si.shmaddr = shmat(si.shmid, 0, 0);
    if (si.shmaddr == (void *) -1) { printf("shmat failed\n"); return 2; }
    si.readOnly = False;
    XImage *img = XShmCreateImage(dpy, DefaultVisual(dpy, 0), (unsigned) DefaultDepth(dpy, 0), ZPixmap,
                                  si.shmaddr, &si, W, H);
    if (!img) { printf("XShmCreateImage failed\n"); return 2; }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            XPutPixel(img, x, y, (unsigned long) ((x * 7 + y * 131) & 0xffffff));
    err = 0;
    XShmAttach(dpy, &si);
    XSync(dpy, False);
    if (err) { printf("XShmAttach: X error %d (the server refused the id)\n", err); return 1; }
    XShmPutImage(dpy, win, gc, img, 0, 0, 0, 0, W, H, False);
    XSync(dpy, False);
    XImage *back = XGetImage(dpy, win, 0, 0, W, H, AllPlanes, ZPixmap);
    long wrong = 0;
    for (int y = 0; back && y < H; y++)
        for (int x = 0; x < W; x++)
            if (XGetPixel(back, x, y) != (unsigned long) ((x * 7 + y * 131) & 0xffffff)) wrong++;
    printf("window: %ld of %d pixels differ from the client's image\n", wrong, W * H);
    XShmDetach(dpy, &si); XSync(dpy, False);
    if (back) XDestroyImage(back);
    img->data = NULL; XDestroyImage(img);
    shmdt(si.shmaddr); shmctl(si.shmid, IPC_RMID, 0);
    return wrong ? 1 : 0;
}
C
if [ "$display_ok" = 0 ]; then
    note "no reachable display: c) needs the desktop's own terminal"
elif ! command -v gcc >/dev/null; then
    note "no gcc: the XShm client was not built (the gate installs gcc)"
elif ! gcc -O1 -o "$tmp/xshm" "$tmp/xshm.c" -lX11 -lXext 2>"$tmp/cc2.log"; then
    note "the XShm client does not compile: $(head -1 "$tmp/cc2.log") (x11proto/libxext-dev?)"
else
    if out=$("$tmp/xshm" 2>&1); then
        ok "XShmAttach with a shmget() id: the server draws the client's memory ($out)"
    else
        bad "XShmAttach with a shmget() id fails: clients fall back to whole images ($out)"
    fi
fi

group "d) a client that is not ours (ffmpeg's x11grab)"
if [ "$display_ok" = 0 ]; then
    note "no reachable display: d) needs the desktop's own terminal"
elif ! command -v ffmpeg >/dev/null; then
    note "no ffmpeg: the plain client was not tried (sudo apt install ffmpeg)"
else
    ffmpeg -hide_banner -loglevel debug -f x11grab -video_size 64x64 -i "$DISPLAY" -frames:v 1 \
        -y "$tmp/grab.png" > "$tmp/ff.log" 2>&1
    if grep -qi "without shared memory" "$tmp/ff.log"; then
        bad "ffmpeg continues without shared memory: every image crosses the socket"
    elif [ -s "$tmp/grab.png" ]; then
        ok "ffmpeg grabbed with shared memory"
    else
        note "ffmpeg wrote no frame: $(tail -1 "$tmp/ff.log")"
    fi
fi

group "e) WeChat's login page"
if ! command -v wechat >/dev/null; then
    note "WeChat is not installed"
elif [ "$display_ok" = 0 ]; then
    note "no reachable display: the QR can only be looked at in the desktop's terminal"
else
    note "run 'wechat' and scan the QR: a crisp QR is c) working for the embedded Chromium; a faded QR"
    note "with a spinner is its fallback when the server refuses its segment (c) then says why"
fi

printf '\n%d passed, %d failed, %d noted\n' "$pass" "$fail" "$notes"
exit "$fail"
