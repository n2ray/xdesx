set -eu
umask 077
unset XDESX_WM_MODE XDESX_WM_START_FAILED
# One desktop: :19 is one X server, and two shells over it split its window manager and its panel between them (beta.50:
# xfwm4 under one shell, the panel under the other, two X servers, a black screen). The app starts one shell and the
# runtime serializes its starts; this is the second line - a shell that a second start got going anyway ends here,
# before it starts anything, so there is no X of its own and no panel or window manager to end later. mkdir is the one
# race-free test Android's shell has. What a killed shell leaves behind is cleared by the app before its next start.
mkdir "$XDG_RUNTIME_DIR/desktop" 2>/dev/null || exit 1
# Child stdin is the controller's pipe. Its EOF also arrives if Android kills the activity process.
scale=100
if [ -r run/panel-state ]; then read -r scale < run/panel-state || :; fi
export XCURSOR_SIZE=$(( (24 * scale + 50) / 100 ))
# xdesx's own panel and frames size themselves by the UI size: GTK's window scale (XSETTINGS below 200%) is not theirs
export GDK_SCALE=1
children=""
stop_children() { for pid in $children; do kill "$pid" 2>/dev/null || :; done; }
trap 'stop_children; rmdir "$XDG_RUNTIME_DIR/desktop" 2>/dev/null || :' EXIT
# A signal ends the desktop the way the controller's EOF does. Without this, SIGTERM killed this shell and left the X
# server, the window manager and the panel of that start running - attached to their own X, with nothing to draw on
# them and nothing to start them again (beta.48: a desktop of an earlier start, still there after the app's own end).
trap 'stop_children; exit 1' TERM INT HUP
# Burrow, where Android's kernel refuses SysV IPC, keeps the objects it emulates as files named by their id in
# <rootfs>/tmp/.burrow-ipc (a segment marked removed is r<id>). The X server below runs outside the sandbox as
# the same uid, so it can map a guest client's segment through that directory -- which is how MIT-SHM works for a
# client that hands it an id (XShmAttach: every Chromium pool, and WeChat's login QR arrives no other way).
export XDESK_BURROW_IPC="$PWD/../linux/rootfs/tmp/.burrow-ipc"
(
  unset LD_LIBRARY_PATH
  exec /system/bin/app_process / --nice-name=xdesx-x11 com.termux.x11.CmdEntryPoint :19 -ac -nolisten tcp -nolisten local
) &
server=$!
children="$server"
"$PWD/bin/dbus-daemon" --config-file="$PWD/dbus.conf" --nofork &
bus=$!
children="$bus $children"
ready=false
for i in $(seq 1 120); do
  if [ -S "$XDG_RUNTIME_DIR/bus" ] && "$PWD/bin/xdesx-window" --check-display; then
    ready=true
    break
  fi
  kill -0 "$server" && kill -0 "$bus" || exit 1
  sleep .1
done
[ "$ready" = true ] || exit 1
# The guest's host name, for the window manager below: it runs here, outside the guest, and every window of a guest
# program names that program's nodename in WM_CLIENT_MACHINE (Burrow's, from the guest's /etc/hostname).  Without it
# xfwm4 takes each of them for a window of another machine and titles it "name (on xdesx)".  A guest image without
# the file simply names nothing, and titles stay as they were.
if [ -r "$PWD/../linux/rootfs/etc/hostname" ]; then
    guest_hostname=""
    if read -r guest_hostname < "$PWD/../linux/rootfs/etc/hostname" && [ -n "$guest_hostname" ]; then
        export XDESK_LOCAL_HOSTS="$guest_hostname"
    fi
fi
"$PWD/lib/xfce4/xfconf/xfconfd" &
children="$! $children"
# Only the lock holder may claim the one-shot setting. Keep an explicit
# developer request separate from the persistent desktop preference.
try_xdesx_wm() {
    persistent=false
    automatic=false
    if [ "${XDESX_WM_TRIAL:-}" = compat ]; then
        return 1
    elif [ "${XDESX_WM_TRIAL:-}" = wm ]; then
        mode=wm
    elif [ "${XDESX_WM_TRIAL:-}" = layers ] || [ "${XDESX_WM_TRIAL:-}" = render ]; then
        mode=layers
    elif [ -f run/xdesx-wm-once ] && [ ! -L run/xdesx-wm-once ]; then
        mode=$(cat run/xdesx-wm-once) || return 1
        case "$mode" in layers|"") ;; *) return 1 ;; esac
        rm run/xdesx-wm-once || return 1
    elif [ -f config/xdesx-wm ] && [ ! -L config/xdesx-wm ]; then
        mode=$(cat config/xdesx-wm) || return 1
        [ "$mode" = layers ] || return 1
        persistent=true
    elif [ "${XDESX_WM_AUTO:-}" = 1 ] && [ ! -e config/xdesx-wm-compat ]; then
        mode=layers
        automatic=true
    else
        return 1
    fi
    set -- --ready-fd 3
    if [ "$mode" = layers ]; then set -- --layers "$@"; fi
    marker=$(mktemp "$TMPDIR/xdesx-wm.XXXXXX") || return 1
    "$PWD/bin/xdesx-wm" "$@" 3>"$marker" &
    wm=$!
    children="$wm $children"
    # The WM acknowledges ownership of the root on fd 3. Keep stdin for the
    # controller, and bound the wait even if the child never reaches XOpenDisplay.
    for i in $(seq 1 40); do
        kill -0 "$wm" 2>/dev/null || break
        if [ -s "$marker" ] && IFS= read -r answer < "$marker"; then
            [ "$answer" = ready ] || break
            rm -f "$marker"
            if [ "$mode" = layers ]; then
                export XDESX_WM_MODE=layers
            else
                export XDESX_WM_MODE=wm
            fi
            return 0
        fi
        sleep .05
    done
    # An unresponsive trial may already own the root. Reap it before xfwm4 starts.
    kill -KILL "$wm" 2>/dev/null || :
    wait "$wm" 2>/dev/null || :
    children=${children#* }
    rm -f "$marker"
    if [ "$persistent" = true ]; then
        # A broken binary must not delay every subsequent start. Record the
        # failure only for the panel of this fallback session.
        rm -f config/xdesx-wm || :
    fi
    if [ "$persistent" = true ] || [ "$automatic" = true ]; then
        (set -C; : > config/xdesx-wm-compat) 2>/dev/null || :
    fi
    export XDESX_WM_START_FAILED=1
    echo "xdesx-wm did not start, falling back to xfwm4" >&2
    return 1
}
if [ -n "${XDESX_WM_TRIAL:-}" ]; then
    echo "xdesx trial: wm=$XDESX_WM_TRIAL damage=${XDESX_WM_DAMAGE:-0} async=${XDESX_WM_ASYNC:-0} direct=${XDESX_WM_DIRECT:-0} trace=${XDESX_WM_TRACE:-0} compact=${XDESX_WM_COMPACT:-0} motion=${XDESX_WM_MOTION:-0} gpu=${XDESX_WM_GPU:-0} boost=${XDESX_WM_BOOST:-0}"
fi
if ! try_xdesx_wm; then
    "$PWD/bin/xfwm4" --compositor=on &
    children="$! $children"
fi
"$PWD/bin/xdesx-panel" &
children="$! $children"
read -r stop || :
