#!/system/bin/sh
# ADB-shell audio guard. Keep recovery outside the frame reader process.
# One Android user, one target. No volume changes and no audio recording.
set -eu
umask 077
case "${1:-}" in
  red) pkg=com.xingin.xhs ;;
  dy) pkg=com.ss.android.ugc.aweme ;;
  *) pkg=$1
     case "$pkg" in *[!A-Za-z0-9_.]*|.*|*.|*..*) exit 64 ;; *.*) ;; *) exit 64 ;; esac ;;
esac
kind=$1
state=/data/local/tmp/xd-mcp-lease
fail(){ echo "AUDIO_BLOCKED $1" >&2; exit 1; }
identity(){
  id_line=$(pm list packages --user 0 -U "$pkg" | grep -F "package:$pkg ") || return 1
  uid=${id_line##*uid:}
  case "$uid" in ''|*[!0-9]*) return 1;; esac
  [ "$uid" -ge 10000 ] && [ "$(pm list packages --user 0 --uid "$uid" | grep -c '^package:')" = 1 ]
}
mode(){
  data=$(cmd appops get --user 0 "$pkg" "$1") || return 1
  case "$data" in
    "No operations.
Default mode: "*) value=${data##*Default mode: } ;;
    "$1: "*) value=${data#*: }; value=${value%%;*} ;;
    *) return 1 ;;
  esac
  case "$value" in allow|foreground|ignore|deny) echo "$value";; *) return 1;; esac
}
apply(){
  cmd appops set --user 0 "$pkg" "$1" "$2" >/dev/null && [ "$(mode "$1")" = "$2" ]
}
restore_one(){
  case "$2" in ignore|deny) return 0;; allow|foreground) ;; *) return 1;; esac
  current=$(mode "$1") || return 1
  if [ "$current" = ignore ]; then apply "$1" "$2" || return 1
  elif [ "$current" != "$2" ]; then echo "PRESERVED newer $1" >&2; fi
}
restore(){
  trap - EXIT HUP INT TERM
  identity && [ "$saved_uid" = "$uid" ] || fail IDENTITY_CHANGED
  # Surface destruction may be asynchronous on a worker crash. Give its players time to finish.
  remaining=35
  while [ "$remaining" -gt 0 ] && dumpsys audio |grep 'AudioPlaybackConfiguration piid:' | grep -F "u/pid:$uid/" |grep -q 'state:started'; do
    sleep 0.2
    remaining=$((remaining-1))
  done
  if [ "$remaining" = 0 ];then fail AUDIO_PLAYER_STILL_ACTIVE;fi
  ok=1
  restore_one TAKE_AUDIO_FOCUS "$focus" || ok=0
  restore_one PLAY_AUDIO "$play" || ok=0
  [ "$ok" = 1 ] || fail RECOVERY_REQUIRED
  rm -f "$state/before"
  rmdir "$state"
  echo RESTORED >&2
}
[ "$(getprop ro.build.version.sdk)" = 37 ] || fail API
identity || fail UID
if [ "${2:-}" = recover ]; then
  [ -f "$state/before" ] || fail NO_STATE
  read -r saved_uid play focus owner previous < "$state/before"
  [ "$previous" = "$kind" ] || fail WRONG_APP
  case "$owner" in ''|*[!0-9]*) fail INVALID_STATE;; esac
  ! kill -0 "$owner" 2>/dev/null || fail SESSION_RUNNING
  restore
  exit
fi
[ "${2:-}" = granted ] || fail NO_GRANT
[ ! -e /data/local/tmp/xdesk-cover-muted ] || fail COVER_ACTIVE
# Do not mute a package with a visible task or an already playing track.
tasks=$(dumpsys activity activities) || fail NO_TASKS
echo "$tasks" |grep -q 'Display #0' || fail NO_DISPLAY
if echo "$tasks" |grep -F "$pkg" |grep -E ' U=0 | u0 ' |grep -Eq 'visible=true|visibleRequested=true|topResumedActivity='; then fail VISIBLE; fi
unset tasks
audio=$(dumpsys audio) || fail NO_PLAYER_INFO
players=$(echo "$audio" |grep 'AudioPlaybackConfiguration piid:' || true)
unset audio
if echo "$players" |grep -F "u/pid:$uid/" |grep -q 'state:started'; then fail PLAYING; fi
unset players
mkdir "$state" || fail SESSION_OR_RECOVERY_PENDING
play=$(mode PLAY_AUDIO) && focus=$(mode TAKE_AUDIO_FOCUS) || { rmdir "$state"; fail UNKNOWN_MODE; }
saved_uid=$uid
echo "$uid $play $focus $$ $kind" > "$state/before" || { rm -f "$state/before"; rmdir "$state"; fail SAVE_FAILED; }
trap restore EXIT
trap 'exit 1' HUP INT TERM
for op in PLAY_AUDIO TAKE_AUDIO_FOCUS; do
  old=$(mode "$op") || fail UNKNOWN_MODE
  expected=$play; if [ "$op" = TAKE_AUDIO_FOCUS ];then expected=$focus;fi
  [ "$old" = "$expected" ] || fail MODE_CHANGED
  case "$old" in ignore) ;; deny) fail USER_DENIED;; *) apply "$op" ignore || fail "$op";; esac
done
identity && [ "$uid" = "$saved_uid" ] || fail IDENTITY_CHANGED
# The worker holds our stdin open. Its exit also closes the pipe on forced revocation.
echo "$uid"
read -r _ || true
