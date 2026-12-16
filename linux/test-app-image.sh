#!/bin/sh
# Run against the exported rootfs in an offline container with an X11 display.
set -eu
sh /src/lorie-app/src/main/assets/linux/xdesk-update
test -z "$(dpkg --audit)"
runuser -u xdesk -- sh /src/linux/test-xdesx-run.sh
runuser -u xdesk -- sh /src/linux/audio/test-routes.sh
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
    /tmp/test-file-chooser &
    client=$!
    trap "kill $client 2>/dev/null || true" EXIT
    for i in $(seq 1 50); do
        if xwininfo -root -tree | grep -F xdesx-picker-test; then exit 0; fi
        sleep 0.2
    done
    exit 1
'
