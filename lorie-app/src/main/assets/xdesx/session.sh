set -eu
umask 077
unset XDESX_WM_MODE XDESX_WM_START_FAILED
# One desktop: :19 is one X server, and two shells over it split its window manager and its panel between them (beta.50:
# the window manager under one shell, the panel under the other, two X servers, a black screen). The app starts one shell and the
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
  # The X server inherits the decision, never the WM or desktop clients.
  export XDESX_GPU_RESULT="" XDESX_GPU_LIMIT=off
  unset XDESX_GPU_STATE
  gpu_session() {
    state="$PWD/cache/gpu3"
    mkdir -p "$state" || return 1
    export XDESX_GPU_STATE="$state"
    # The probe ABI, system build and APK identity scope the cache. The actual
    # renderer + GLES version must also match inside the X server on every hit.
    identity="gpu3.2 ${XDESX_GPU_BUILD:-} ${CLASSPATH:-}"
    result=""
    source=probe
    if [ -f "$state/armed" ]; then
      rm -f "$state/armed" "$state/record" || return 1
      echo "gpu3: previous startup incomplete, safe session" >&2
      return 0
    fi
    if [ "${XDESX_GPU_CACHE:-0}" = 1 ] && [ -n "${XDESX_GPU_BUILD:-}" ] &&
        [ -f "$state/record" ] && [ ! -L "$state/record" ] &&
        [ "$(wc -c <"$state/record")" -le 2048 ]; then
      {
        IFS= read -r key && IFS= read -r digest && body=$(cat) &&
        [ "$key" = "$identity" ] &&
        [ "$digest" = "$(printf '%s' "$body" | sha256sum)" ] &&
        { result="$body"; source=cache; }
      } <"$state/record" || :
    fi
    if [ -z "$result" ]; then
      if ! result=$(/system/bin/timeout -s KILL 2 "$PWD/bin/xdesx-gpu-probe" </dev/null); then
        echo "gpu3: probe failed, safe session" >&2
        return 0
      fi
      source=probe
      if [ "${XDESX_GPU_CACHE:-0}" = 1 ] && [ -n "${XDESX_GPU_BUILD:-}" ] &&
          tmp=$(mktemp "$state/cache.XXXXXX"); then
        digest=$(printf '%s' "$result" | sha256sum) &&
        printf '%s\n%s\n%s\n' "$identity" "$digest" "$result" >"$tmp" &&
        mv -f "$tmp" "$state/record" || rm -f "$tmp"
      fi
    fi
    # A runtime fault survives the next start. A fresh probe after that
    # retries the capability without ever promoting it in the failing session.
    limit=all
    if [ -f "$state/limit" ]; then
      limit=off
      if IFS= read -r level <"$state/limit" && [ "$level" = copy ]; then limit=copy; fi
      rm -f "$state/limit" "$state/record" || return 1
    fi
    export XDESX_GPU_RESULT="$result" XDESX_GPU_LIMIT="$limit"
    echo "gpu3: source=$source limit=$limit" >&2
  }
  case "${XDESX_GLAMOR_SYNC:-off}" in
    copy|idle|sparse) gpu_session || echo "gpu3: state unavailable, safe session" >&2 ;;
  esac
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
# Starts the window manager in one mode and waits until it owns the desktop.
start_wm() {
    mode=$1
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
            export XDESX_WM_MODE="$mode"
            return 0
        fi
        sleep .05
    done
    # An unresponsive one may already own the root. Reap it before the next starts.
    kill -KILL "$wm" 2>/dev/null || :
    wait "$wm" 2>/dev/null || :
    children=${children#* }
    rm -f "$marker"
    echo "xdesx-wm did not start ($mode)" >&2
    return 1
}
if [ -n "${XDESX_WM_TRIAL:-}" ]; then
    echo "xdesx trial: wm=$XDESX_WM_TRIAL damage=${XDESX_WM_DAMAGE:-0} async=${XDESX_WM_ASYNC:-0} direct=${XDESX_WM_DIRECT:-0} trace=${XDESX_WM_TRACE:-0} compact=${XDESX_WM_COMPACT:-0} motion=${XDESX_WM_MOTION:-0} gpu=${XDESX_WM_GPU:-0}"
fi
# Window frames and focus without the compositor are still a desktop to save
# work on; the panel tells the user. Without either there is no desktop, and
# the app reports the failed start.
if [ "${XDESX_WM_TRIAL:-}" = wm ]; then
    start_wm wm || exit 1
elif ! start_wm layers && ! start_wm layers; then
    start_wm wm || exit 1
    export XDESX_WM_START_FAILED=1
fi
"$PWD/bin/xdesx-panel" &
children="$! $children"
read -r stop || :
