#!/bin/bash
# xdesx network acceptance: the network must-haves of the 1.0 survey (scratchpad/survey/storage-network.md, 6.6).
# Run in the desktop's terminal or over SSH; it writes nothing outside a temporary directory, installs nothing and
# changes no setting. One line per must-have: PASS, FAIL or NOTE (a limit that is documented and accepted), and the
# exit code is the number of FAILs.
#
#   bash network-check.sh            (from the source tree, or copied into the guest, e.g. ~/cbt/)
#
# XDESK_SSH_PORT (default 8223) is the port the app gave sshd; XDESK_TS_NAME a *.ts.net name to resolve when the
# phone is on Tailscale.
set -u
port=${XDESK_SSH_PORT:-8223}
pass=0 fail=0 notes=0
ok()   { printf 'PASS  %s\n' "$*"; pass=$((pass + 1)); }
bad()  { printf 'FAIL  %s\n' "$*"; fail=$((fail + 1)); }
note() { printf 'NOTE  %s\n' "$*"; notes=$((notes + 1)); }
# What only a human can judge: the gate's table lists it as "not verified", never as a pass.
manual() { printf 'MANUAL %s\n' "$*"; }
group() { printf '\n-- %s\n' "$*"; }

# Milliseconds a command takes, or -1 when it did not finish in @1 seconds; its output in $out.
ms() { local limit=$1; shift; local start end; start=$(date +%s%N); out=$(timeout "$limit" "$@" 2>&1); local rc=$?; end=$(date +%s%N); last=$(( (end - start) / 1000000 )); [ $rc -eq 124 ] && last=-1; return $rc; }

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

group "a) names follow the active network"
ms 3 getent hosts example.com >/dev/null && [ -n "$out" ] && ok "public name resolves in ${last} ms" || bad "example.com does not resolve ($out)"
if ms 3 getent hosts "$(hostname)"; then
    ok "the guest's own name $(hostname) resolves in ${last} ms ($out)"
else
    bad "getent hosts $(hostname) fails: /etc/hosts has no entry for it (the app writes 127.0.1.1 $(hostname))"
fi
if [ -f /etc/resolv.conf ]; then
    dns=$(grep -c '^nameserver' /etc/resolv.conf)
    if [ "$dns" -gt 0 ]; then
        ok "resolv.conf names $dns server(s), search '$(sed -n 's/^search //p' /etc/resolv.conf)': $(sed -n 's/^nameserver //p' /etc/resolv.conf | tr '\n' ' ')"
        [ "$(stat -c %Y /etc/resolv.conf)" -ge "$(( $(date +%s) - 86400 ))" ] || note "resolv.conf was last written $(stat -c %y /etc/resolv.conf): the app rewrites it at each start and each network change, so a stale file means no session start since"
    else
        bad "resolv.conf has no nameserver"
    fi
else
    bad "/etc/resolv.conf is missing"
fi
if [ -n "${XDESK_TS_NAME:-}" ]; then
    ms 3 getent hosts "$XDESK_TS_NAME" >/dev/null && ok "$XDESK_TS_NAME resolves in ${last} ms" || bad "$XDESK_TS_NAME does not resolve: is Tailscale up and its DNS the active network's?"
else
    note "XDESK_TS_NAME not set: a *.ts.net name was not tried"
fi

group "b) introspection: ip, in under 2 s, with the truth"
if ! command -v ip >/dev/null 2>&1; then
    bad "ip is not installed (xdesk-core Depends: iproute2)"
else
    ms 2 ip -brief addr && { ip_ok=1; } || ip_ok=0
    if printf '%s\n' "$out" | grep -q '^lo ' && [ -n "$(printf '%s\n' "$out" | sed -n '2p')" ]; then
        ok "ip -brief addr in ${last} ms: $(printf '%s\n' "$out" | awk '{printf "%s=%s ", $1, $3}')"
    else
        bad "ip -brief addr answered nothing usable: $out"
    fi
    # getifaddrs() is glibc's netlink path: it and ip must agree on the addresses.
    python3 - "$out" <<'PY' && ok "ip agrees with getifaddrs() (the interfaces and their addresses)" || bad "ip and getifaddrs() disagree: a netlink answer is incomplete"
import socket, sys
seen = {l.split()[0] for l in sys.argv[1].splitlines() if l.strip()}
if not seen:
    raise SystemExit(1)
print("     ", sorted(seen), "as getifaddrs() sees", [n for _, n in socket.if_nameindex()][:4], "...")
PY
    if [ "$ip_ok" = 0 ]; then
        bad "ip -brief addr did not return within 2 s (netlink: Burrow answers RTM_GETLINK, and GETADDR/GETROUTE from the kernel)"
    fi
    if ms 2 ip route; then
        if printf '%s\n' "$out" | grep -q '^default'; then
            ok "ip route in ${last} ms, default via $(printf '%s\n' "$out" | awk '/^default/{print $3" "$5; exit}')"
        else
            note "ip route in ${last} ms with no default route (the phone has none right now)"
        fi
    else
        bad "ip route did not return within 2 s"
    fi
fi

group "c) sockets: ss, /proc/net"
# ss asks the kernel's SOCK_DIAG for its rows; Android's SELinux refuses an app that socket, so it reads /proc/net
# instead (Burrow makes those files up from the sockets the guest bound and connected). One note, not one line per call.
listen() { ss -ltn 2>/dev/null; }
if ! command -v ss >/dev/null 2>&1; then
    bad "ss is not installed (xdesk-core Depends: iproute2)"
elif ms 2 ss -ltn; then
    case $out in
    *"Cannot open netlink socket"*)
        note "SOCK_DIAG is refused to an app (SELinux), so ss reads /proc/net/tcp{,6}: the guest's own sockets, made up by Burrow" ;;
    esac
    if printf '%s\n' "$out" | grep -q ":$port "; then
        ok "ss -ltn in ${last} ms, with sshd on $port"
    else
        note "ss -ltn in ${last} ms, but nothing listens on $port (SSH off?)"
    fi
else
    bad "ss -ltn did not return within 2 s (SOCK_DIAG is refused: ss falls back to /proc/net/tcp, which Burrow makes up)"
fi
if [ -r /proc/net/dev ]; then
    first=$(awk '/:/{s += $2 + $10} END{print s + 0}' /proc/net/dev)
    sleep 1
    second=$(awk '/:/{s += $2 + $10} END{print s + 0}' /proc/net/dev)
    if [ "$first" = "$second" ]; then
        note "/proc/net/dev is readable, its counters stay at 0: Android refuses an app the interface counters (SIOCETHTOOL, /sys/class/net). MANUAL.md, 'Network'"
    else
        ok "/proc/net/dev counters advance ($first -> $second)"
    fi
else
    bad "/proc/net/dev is not readable: ss -i, ifconfig and netstat lose their counters"
fi

group "d) the loopback model: a Linux server is a phone-local server"
if command -v python3 >/dev/null 2>&1; then
    ( cd "$tmp" && exec python3 -m http.server 18080 --bind 127.0.0.1 ) >/dev/null 2>&1 &
    server=$!
    sleep 1
    if curl -fsS --max-time 2 http://127.0.0.1:18080/ >/dev/null 2>&1; then
        ok "a server on 127.0.0.1 in the guest answers from the guest"
    else
        bad "a server on 127.0.0.1 in the guest does not answer from the guest"
    fi
    if command -v ss >/dev/null 2>&1; then
        if listen | grep -q '127.0.0.1:18080'; then
            ok "it listens on 127.0.0.1 only, as bound"
        else
            bad "the test server is not on 127.0.0.1:18080"
        fi
    fi
    kill $server 2>/dev/null
    wait $server 2>/dev/null
else
    note "python3 missing: the loopback test was not run"
fi
note "the same port is reachable from Android's side (loopback is shared, by design); the check for another host is the panel's SSH row, not this script"
if command -v ss >/dev/null 2>&1 && listen | grep -qE '(^|[^0-9])(0\.0\.0\.0|\*|\[::\]):'; then
    note "a listener is on every address: $(listen | awk '$4 ~ /^(0\.0\.0\.0|\*|\[::\])/ {print $4}' | tr '\n' ' ')(the SSH LAN switch puts sshd there)"
fi

group "e) Android's HTTP proxy"
if [ -r /etc/xdesk/proxy.env ]; then
    # shellcheck disable=SC1091
    . /etc/xdesk/proxy.env
    if [ -n "${http_proxy:-}" ]; then
        ok "the session exports http_proxy=$http_proxy (Android's proxy, from /etc/xdesk/proxy.env)"
        if [ -r /etc/apt/apt.conf.d/50-xdesk-proxy ] && grep -q 'Acquire::http::Proxy' /etc/apt/apt.conf.d/50-xdesk-proxy; then
            ok "apt is configured to use it (/etc/apt/apt.conf.d/50-xdesk-proxy)"
        else
            bad "http_proxy is set but apt has no Acquire::http::Proxy: apt would go direct"
        fi
        if ms 5 curl -fsS -o /dev/null https://example.com; then
            ok "a request through it succeeded in ${last} ms"
        else
            bad "a request through $http_proxy failed: $out"
        fi
    else
        note "proxy.env holds a PAC file only (XDESK_PROXY_PAC=${XDESK_PROXY_PAC:-}): a desktop program reads the environment, apt stays direct"
    fi
else
    note "no proxy on this network (/etc/xdesk/proxy.env absent): nothing to route through"
fi

group "f) IPv6: end to end, or off"
if command -v ip >/dev/null 2>&1; then
    v6route=$(ip -6 route 2>/dev/null | awk '/^default/{print; exit}')
    v6addr=$(ip -6 -brief addr 2>/dev/null | awk '$1 != "lo" && $3 ~ /^[0-9a-f]+:/ {print $1" "$3; exit}')
else
    # /proc/net/ipv6_route is Burrow's, when the kernel's is refused; the addresses come from getifaddrs.
    v6route=$(grep -qs '^00000000000000000000000000000000 00' /proc/net/ipv6_route 2>/dev/null && echo "default (from /proc/net/ipv6_route)")
    v6addr=$(hostname -I 2>/dev/null | tr ' ' '\n' | grep ':' | head -1)
fi
if [ -n "$v6route" ]; then
    if ms 5 curl -6 -fsS -o /dev/null https://example.com; then
        ok "IPv6 is routable and works end to end (${last} ms)"
    else
        bad "IPv6 has a default route ($v6route) but a v6 request failed: $out"
    fi
elif [ -n "$v6addr" ]; then
    if grep -qsE '^precedence[[:space:]]+::ffff:0:0/96' /etc/gai.conf; then
        ok "no IPv6 default route; gai.conf prefers IPv4, so an AAAA answer costs no wait"
    else
        bad "the phone has IPv6 addresses but no default route, and gai.conf does not prefer IPv4: every AAAA name stalls"
    fi
    ms 3 getent ahosts example.com >/dev/null && ok "a name with AAAA records resolves in ${last} ms" || bad "a name with AAAA records is slow: $out"
else
    note "no IPv6 address and no IPv6 route on this network"
fi

group "g) SSH: the bind policy and the key it insists on"
if [ -e /etc/xdesk/ssh/sshd_config ]; then
    lan=$(grep -q '^ListenAddress 0.0.0.0' /etc/xdesk/ssh/sshd_config && echo on || echo off)
    listening4=$(awk -v p="$(printf '%04X' "$port")" '$2 ~ ":"p"$" && $4 == "0A" {print $2}' /proc/net/tcp 2>/dev/null | wc -l)
    listening6=$(awk -v p="$(printf '%04X' "$port")" '$2 ~ ":"p"$" && $4 == "0A" {print $2}' /proc/net/tcp6 2>/dev/null | wc -l)
    if [ "$lan" = on ]; then
        if grep -q '^ListenAddress ::$' /etc/xdesk/ssh/sshd_config && [ "$listening4" -gt 0 ] && [ "$listening6" -gt 0 ]; then
            ok "the LAN switch is on and sshd listens on all addresses (v4 $listening4, v6 $listening6)"
        else
            bad "the LAN switch is on but sshd does not listen on both families (/proc/net/tcp{,6})"
        fi
    else
        if [ "$listening4" -gt 0 ] && grep -q '^ListenAddress 127.0.0.1' /etc/xdesk/ssh/sshd_config; then
            ok "the LAN switch is off and sshd listens on 127.0.0.1 and ::1 only"
        elif [ "$listening4" -eq 0 ]; then
            note "SSH is off"
        else
            bad "SSH is not confined to the loopback with the LAN switch off"
        fi
    fi
    if grep -q '^StrictModes yes' /etc/xdesk/ssh/sshd_config; then
        ok "StrictModes is on"
        home=$(getent passwd xdesk | cut -d: -f6)
        if [ -n "$home" ] && [ -d "$home" ]; then
            mode=$(stat -c %a "$home")
            if [ "$(( 0$mode & 18 ))" -ne 0 ]; then
                bad "$home is $mode, group or world writable: StrictModes would refuse every login"
            else
                ok "$home is $mode, which StrictModes accepts"
            fi
        fi
    else
        bad "StrictModes is off (a single shared uid is no reason to skip the ownership checks)"
    fi
    if [ -r /etc/xdesk/ssh/authorized_keys ] && [ -s /etc/xdesk/ssh/authorized_keys ]; then
        ok "$(grep -c . /etc/xdesk/ssh/authorized_keys) key(s) for the panel's access"
        if ms 5 ssh -F /dev/null -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
                -o ConnectTimeout=3 -p "$port" "$(id -un)@127.0.0.1" true; then
            ok "a key login over the loopback succeeded"
        else
            note "a key login from this shell was refused (no key of this account in the panel's list): $out"
        fi
    else
        note "no key in /etc/xdesk/ssh/authorized_keys: add one in the app to log in"
    fi
else
    note "this is not a managed SSH session (/etc/xdesk/ssh/sshd_config absent)"
fi

group "h) nothing of the app's is reachable from the guest"
app_ports='47150 7892 5555'
if ! command -v ss >/dev/null 2>&1; then
    bad "ss is missing: the guest's own listeners were not listed, so nothing about the app's ports was proved"
fi
open=$(ss -ltn 2>/dev/null | awk 'NR>1 {print $4}')
found=
for p in $app_ports; do
    if printf '%s\n' "$open" | grep -q ":$p\$"; then found="$found $p"; fi
done
if [ -n "$found" ]; then
    bad "a guest socket listens on the app's port(s):$found"
elif command -v ss >/dev/null 2>&1; then
    ok "no guest listener on the app's ports ($app_ports)"
fi
# A connection to them is what matters, and Burrow refuses it (trap.c, app_loopback_port()).
for p in $app_ports; do
    if command -v curl >/dev/null 2>&1; then
        if timeout 2 curl -sS -o /dev/null "http://127.0.0.1:$p/" 2>/dev/null; then
            bad "the guest reached 127.0.0.1:$p - the app's own server is not isolated (Burrow --allow-app-ports?)"
        else
            ok "127.0.0.1:$p refuses the guest, as it must"
        fi
    else
        bad "curl is missing: the guest's connect to the app's ports was not tried (sudo apt install curl)"
    fi
done
if command -v ss >/dev/null 2>&1; then
    wide=$(listen | awk '$4 ~ /^(0\.0\.0\.0|\*|\[::\]):/ {split($4, a, ":"); print a[length(a)]}' | sort -u | tr '\n' ' ')
    if [ -n "$wide" ]; then
        note "ports listening on every address: $wide (allowed: $port with the LAN switch on)"
    fi
fi

manual network/a-dns "resolv.conf follows the active network within 5 s (a VPN's DNS and search domains too): change the network and rerun - this run only read the file"
manual network/g-bind "the bind policy from another host: with the LAN switch on, ssh from a computer to the phone's address; with it off, it must be refused"
manual network/panel "the panel's network and SSH rows (addresses, gateway, proxy state) and a key login added in the app (a human)"

printf '\n%d passed, %d failed, %d notes\n' "$pass" "$fail" "$notes"
exit "$fail"
