#!/bin/sh
# Test the session's event pipe without touching the user's Pulse server.
set -eu
session=$(dirname "$0")/../../lorie-app/src/main/assets/linux/xdesk-session
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export PATH="$work:$PATH" ROUTE_TEST="$work"
cat > "$work/pactl" <<'STUB'
#!/bin/sh
set -eu
[ "$LC_ALL" = C ]
case "$1" in
    subscribe)
        echo "Event 'change' on sink-input #12"
        echo "Event 'new' on source-output #20"
        echo "Event 'new' on sink-input #14"
        echo "Event 'remove' on sink-input #14"
        echo "Event 'remove' on sink #3"
        echo "Event 'new' on sink #4"
        ;;
    list)
        [ "$*" = 'list short sink-inputs' ]
        echo scan >> "$ROUTE_TEST/actions"
        case "$(wc -l < "$ROUTE_TEST/actions" | tr -d ' ')" in
            2) printf '14\t3\tclient\n4\t4294967295\tclient\n'; exit 0 ;;
            3) printf '14\t3\tclient\n'; exit 0 ;;
        esac
        printf '12\t3\tclient\n14\t4294967295\tclient\n15\t0\tclient\n'
        ;;
    move-sink-input)
        echo "$*" >> "$ROUTE_TEST/actions"
        ;;
    *) exit 1 ;;
esac
STUB
chmod +x "$work/pactl"
sh "$session" --watch-audio </dev/null
# First scan clears itself on recheck. Next scan has a valid route.
# Each output device event sees a persistent invalid stream.
cat > "$work/expected" <<'EXPECTED'
scan
scan
scan
scan
scan
move-sink-input 14 @DEFAULT_SINK@
scan
scan
move-sink-input 14 @DEFAULT_SINK@
EXPECTED
diff -u "$work/expected" "$work/actions"
echo 'Audio route checks passed'
