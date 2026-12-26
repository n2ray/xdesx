# Loopback, the app's own ports, and SSH: the decision

Status: decided for 1.0 (network stream, survey 6.2/6.3, must-have h and g). Owner: Lei. Implemented in
`burrow/src/trap.c` (`app_loopback_port()`, `record_socket()`), `assets/linux/xdesk-sshd`, and checked by
`linux/check/network-check.sh` (h, g).

## The fact this is about

The built-in Ubuntu has no network namespace: it *is* the phone's network stack, its interfaces, its routes and its
`127.0.0.1`. That is what makes a Linux server a phone server and what makes the desktop feel native - and it also
means that anything listening on the phone's loopback is reachable from inside Ubuntu, and anything Ubuntu listens on
is reachable from Android.

Until now nothing was decided about the first half. A program in the guest could connect to xdesx's own web server
(`47150`), to the receiver's service (`7892`) and to adbd (`5555`), with no way to tell an accident from an attack.

## Decision 1: the guest may not drive the app's own loopback servers

`burrow/src/trap.c` refuses a guest `connect()` to `127.0.0.1`/`::1` on **47150**, **7892** and **5555** with
`ECONNREFUSED`, the error a program expects when nothing is there. It is on by default; the app cannot switch it off,
and Burrow's `--allow-app-ports` exists only as the door for a future, explicit intent (a feature that *wants* the
guest to talk to the receiver would pass it, and would say so in the panel).

Why these three:

- **47150** is the app's own HTTP server (the web display and the control channel). Nothing in the desktop uses it.
- **7892** is the receiver's port: "share to computer" drives this phone from another device. A browser tab in the
  guest should not be one step from it.
- **5555** is adb over Wi-Fi. It is a shell on the phone; the guest has its own.

What is *not* denied: every other loopback port, in both directions. A program the user starts in Ubuntu (a Jupyter
notebook, a dev server, PostgreSQL) stays reachable from Android at `127.0.0.1` and from the LAN if it binds there -
that is the point of a merged desktop, and `network-check.sh` (d) tests exactly that the guest's own server answers.

Where this is not enough, and the survey says so: there is one uid, so nothing distinguishes "the user's browser" from
"a program the browser started"; a real per-app boundary needs a network namespace, which is what Burrow pretends at
(`unshare(CLONE_NEWNET)` is acknowledged, not made). That stays a "later" item.

The open platform (1.3.0) is the one service that is meant for the guest. It listens on `127.0.0.1` on a random port, only
while its switch is on and the shell service runs, and answers nobody who cannot sign with the key that xdesx puts into the
guest's `~/.config/xdesx/open-v1.json`. It takes a fixed set of commands, never a shell line. The three ports above stay
closed. [What it opens and what it does not protect](security.md#the-open-platform)

## Decision 2: SSH listens on the loopback unless the LAN switch says otherwise, and checks ownership

- Bind policy: `127.0.0.1` and `::1` only, unless the user turns on **Allow from the local network**; then `0.0.0.0`
  and `::`, and the device page lists every address it now answers on (IPv4 *and* global IPv6, Tailscale's `tun*`
  labelled). One switch, one policy, both families - the panel used to list IPv4 only while sshd listened on `::` too.
- Keys only: `PasswordAuthentication no`, `KbdInteractiveAuthentication no`, `PermitEmptyPasswords no`, plus
  `MaxAuthTries 3` and `LoginGraceTime 20` (identity guessing is what the log filled with from a Tailscale peer).
- `StrictModes yes`. It was off because one shared uid makes ownership look meaningless; but the *modes* are real
  (0700 for `~/.ssh`, 0600 for keys, 0755 for `~`), Burrow reports files of the real uid as the emulated ids that
  wrote them, and sshd runs as the guest's root. So the checks pass where they should, and a home that someone made
  group-writable stops being a silent hole. `network-check.sh` (g) reads the effective config, the actual listening
  sockets in `/proc/net/tcp{,6}` (Burrow's, on Android) and the home's mode, and reports a FAIL when they disagree.

## What a check can and cannot see

`network-check.sh` (h) proves the three ports refuse the guest and that no guest socket listens on them; (d) proves the
guest's own server is reachable in the guest and on the loopback. It cannot prove what another device sees - that is
the panel's SSH row and the human half of the survey (connect from a laptop on the LAN, then turn the switch off).
