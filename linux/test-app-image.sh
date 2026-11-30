#!/bin/sh
# Run against the exported rootfs in an offline container with an X11 display.
set -eu
export XDESX_APPS_ONLY=1
sh /src/lorie-app/src/main/assets/linux/xdesk-update
test -z "$(dpkg --audit)"
test -s /usr/share/applications/mimeinfo.cache
fc-match -f '%{family}' ':charset=1f600:family=Noto Color Emoji' | grep -F 'Noto Color Emoji'
runuser -u xdesk -- sh -ec 'test -d "$(xdg-user-dir DOWNLOAD)" && test "$(xdg-user-dir DOWNLOAD)" != "$HOME"'
export XDG_RUNTIME_DIR=/tmp/portal-runtime
install -d -m 700 -o xdesk -g xdesk "$XDG_RUNTIME_DIR"
runuser -u xdesk -- dbus-run-session -- sh -ec '
    addr=/org/freedesktop/portal/desktop
    dbus-send --session --type=method_call --print-reply --reply-timeout=20000 \
      --dest=org.freedesktop.portal.Desktop "$addr" org.freedesktop.DBus.Properties.Get \
      string:org.freedesktop.portal.FileChooser string:version | grep uint32
    dbus-send --session --type=method_call --print-reply --reply-timeout=20000 \
      --dest=org.freedesktop.impl.portal.desktop.gtk "$addr" org.freedesktop.impl.portal.FileChooser.OpenFile \
      objpath:/org/freedesktop/portal/desktop/request/1/test string:test.app string: string:xdesx-picker-test \
      dict:string:variant: > /tmp/picker-reply 2>&1 &
    for i in $(seq 1 50); do
        if xwininfo -root -tree | grep -F xdesx-picker-test; then exit 0; fi
        sleep 0.2
    done
    cat /tmp/picker-reply >&2
    exit 1
'
