#!/system/bin/sh
# Sound guard of an agent session, run as the shell user in a process of its own.
#   start APP   PKG, or PKG@USER for a dual app. Mutes the app, prints MUTED and holds it until stdin ends or says how the session ended
#   recover     gives an app its sound back that a killed guard left muted
# The app's former modes are kept in $state. No volume is changed and nothing is recorded.
set -u
umask 077
state=/data/local/tmp/xd-mcp-lease
fail(){ echo "$1"; exit 1; }
split(){ pkg=${1%%@*} user=0; case "$1" in *@*) user=${1#*@};; esac; }
uid_of(){
  uid=$(pm list packages --user "$user" -U "$pkg" | grep -F "package:$pkg ") || return 1
  uid=${uid##*uid:}
  case "$uid" in ''|*[!0-9]*) return 1;; esac
  [ $((uid % 100000)) -ge 10000 ] && [ "$(pm list packages --user "$user" --uid "$uid" | grep -c '^package:')" = 1 ]
}
mode(){
  data=$(cmd appops get --user "$user" "$pkg" "$1") || return 1
  case "$data" in
    "No operations.
Default mode: "*) value=${data##*Default mode: } ;;
    "$1: "*) value=${data#*: }; value=${value%%;*} ;;
    *) return 1 ;;
  esac
  case "$value" in allow|foreground|ignore|deny) echo "$value";; *) return 1;; esac
}
apply(){ cmd appops set --user "$user" "$pkg" "$1" "$2" >/dev/null && [ "$(mode "$1")" = "$2" ]; }
playing(){ dumpsys audio | grep 'AudioPlaybackConfiguration piid:' | grep -F "u/pid:$uid/" | grep -q 'state:started'; }
restore_one(){
  case "$2" in allow|foreground) ;; *) return 0;; esac
  # Someone else's newer choice stays
  [ "$(mode "$1")" != ignore ] || apply "$1" "$2"
}
restore(){
  trap '' HUP INT TERM
  trap - EXIT
  # Uninstalled or installed anew meanwhile: there is nothing of ours to undo
  if uid_of && [ "$saved" = "$uid" ]; then
    if [ "$how" != shown ]; then
      # Its screen is gone, its players may take a moment. What still plays then is a service the session started.
      n=0
      while playing; do
        n=$((n+1))
        [ "$n" != 15 ] || am stop-app --user "$user" "$pkg" >/dev/null 2>&1 || am force-stop --user "$user" "$pkg"
        [ "$n" -lt 40 ] || fail STILL_PLAYING
        sleep 0.2
      done
    fi
    restore_one TAKE_AUDIO_FOCUS "$focus" && restore_one PLAY_AUDIO "$play" || fail RECOVERY_REQUIRED
  fi
  rm -f "$state/before"
  rmdir "$state"
}
# Waits for a guard that is still finishing, and finishes for one that was killed
recover(){
  n=0
  while [ -d "$state" ]; do
    if read -r saved play focus owner app 2>/dev/null < "$state/before"; then
      split "$app"
      kill -0 "$owner" 2>/dev/null || { how=closed; restore; return; }
    elif [ "$n" -gt 5 ]; then rm -f "$state/before"; rmdir "$state" 2>/dev/null # it ended before it muted anything
    fi
    n=$((n+1))
    [ "$n" -lt 60 ] || return 1
    sleep 0.2
  done
}
case "${1:-}" in
  recover) recover; exit ;;
  start) ;;
  *) exit 64 ;;
esac
wanted=$2
split "$wanted"
case "$pkg" in *[!A-Za-z0-9_.]*|.*|*.|*..*) exit 64 ;; *.*) ;; *) exit 64 ;; esac
case "$user" in ''|*[!0-9]*) exit 64 ;; esac
recover || fail SOUND_BUSY
split "$wanted" # recover may have named another
uid_of || fail APP_UNSUPPORTED
# The other user of these modes, the cover screen's mute
[ ! -e /data/local/tmp/xdesk-cover-muted ] || fail SOUND_BUSY
! playing || fail APP_PLAYING
play=$(mode PLAY_AUDIO) && focus=$(mode TAKE_AUDIO_FOCUS) || fail SOUND_FAILED
mkdir "$state" || fail SOUND_BUSY
saved=$uid
how=closed
# On the disk before anything is muted: the phone keeps the modes over a power loss, so it must keep this too
echo "$uid $play $focus $$ $wanted" > "$state/before" && fsync "$state/before" || { rm -f "$state/before"; rmdir "$state"; fail SOUND_FAILED; }
trap restore EXIT
trap 'exit 1' HUP INT TERM
for op in PLAY_AUDIO TAKE_AUDIO_FOCUS; do
  case "$(mode "$op")" in ignore|deny) ;; *) apply "$op" ignore || fail SOUND_FAILED;; esac
done
echo MUTED
read -r how || true
