set -eu
umask 077
# Child stdin is the controller's pipe. Its EOF also arrives if Android kills the activity process.
scale=100
if [ -r run/panel-state ]; then read -r scale < run/panel-state || :; fi
export XCURSOR_SIZE=$(( (24 * scale + 50) / 100 ))
# xdesx's own panel and frames size themselves by the UI size: GTK's window scale (XSETTINGS below 200%) is not theirs
export GDK_SCALE=1
children=""
stop_children() { for pid in $children; do kill "$pid" 2>/dev/null || :; done; }
trap stop_children EXIT
# A signal ends the desktop the way the controller's EOF does. Without this, SIGTERM killed this shell and left the X
# server, the window manager and the panel of that start running - attached to their own X, with nothing to draw on
# them and nothing to start them again (beta.48: a desktop of an earlier start, still there after the app's own end).
trap 'stop_children; exit 1' TERM INT HUP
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
# xfwm4 takes each of them for a window of another machine and titles it "name (on xdesk)".  A guest image without
# the file simply names nothing, and titles stay as they were.
if [ -r "$PWD/../linux/rootfs/etc/hostname" ]; then
    guest_hostname=""
    if read -r guest_hostname < "$PWD/../linux/rootfs/etc/hostname" && [ -n "$guest_hostname" ]; then
        export XDESX_LOCAL_HOSTS="$guest_hostname"
    fi
fi
"$PWD/lib/xfce4/xfconf/xfconfd" &
children="$! $children"
"$PWD/bin/xfwm4" --compositor=on &
children="$! $children"
"$PWD/bin/xfce4-panel" --disable-wm-check &
children="$! $children"
read -r stop || :
