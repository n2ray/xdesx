# linux/check — the acceptance checks and the gate

Each area in the 1.0 gate prints `PASS`/`FAIL`/`NOTE` per item, `MANUAL` for what
only a human (or adb from a computer) can judge, and exits non-zero on FAIL.

- `all.sh` — the gate. It installs the test tools its areas need (one list at the top, apt, recorded in
  `~/.xdesk-test-pkgs`), stops if a tool is still missing, makes the video areas' test assets (`~/cbt/v.mp4`,
  `~/cbt/t.html`), then runs every area under a timeout and prints one table: check / PASS, FAIL, MANUAL, SIGNED or
  READ / the first FAIL line. The full log is `~/xdesk-gate-<time>.log`. `--long` adds audio's ten-minute load test
  and lifecycle's one-hour soak; `XDESK_CHECK_TIMEOUT` is the seconds one area gets (400 by default, 1800 with
  `--long`).
- `host.sh` — the same gate's adb side, run from the computer the phone is on. Where `all.sh` runs in the desktop's
  terminal (and cannot reach adb), `host.sh` runs the items that need the phone: lifecycle a-i, the panel's published
  ends, the notification listener and the battery, the input bridge's log lines, the install and the Mac session. It
  prints `PASS`/`FAIL`/`NOTE`/`MANUAL` per item, with the item's key as the first word, and writes what it read into
  `~/.config/xdesk/host-report` (and, over ssh, into the guest where the gate runs).

## What a MANUAL item is worth

Every `MANUAL` line carries the key of its item as its first word — `MANUAL corners/ends …`, `MANUAL lifecycle/g …` —
and two files answer it, both for one beta (`--beta`, or `XDESK_BETA`):

- `~/.config/xdesk/host-report` — `<key> PASS|FAIL|NOTE <date> <beta>`, written by `host.sh`. A `PASS` shows the item
  as **READ** in the table, a `FAIL` stops the area, a `NOTE` (read, but inconclusive) leaves the item a human's.
- `~/.config/xdesk/gate-signoff` — `<area> <item-key> <date> <beta>`, written by the owner after looking. That item
  shows as **SIGNED**. A failed read is never signed away: `FAIL` wins over a signature.

The key is the only thing that ties the three together (`MANUAL lifecycle/g` is `lifecycle g <date> <beta>` in the
sign-off file), and `verdicts.sh` is the one place that knows both formats — `all.sh` and `host.sh` source it.

A line names the version it was written for, so a new beta needs the items whose area changed judged again, and the
old lines stay in the file as the record of what was judged when. Without a beta neither file is counted and every
MANUAL item stays one; the gate's closing summary prints how many lines name another beta.

Exit status: `0` every area held and every MANUAL item is signed or read; `1` an area failed (or the tools did, before
any area ran); `3` every automated assertion held but some items are still unsaid — a picture's colour, sound by ear, a
monitor that was not plugged in, the other session kind, a Mac at the other end. Treat 3 as "not green yet", never as a
pass: a gate that passes without testing is no gate.

What the areas assert, and the three rules they follow:

- a tool the check needs is installed by `all.sh`, and its absence is a FAIL, never a silent NOTE (`need <cmd> "why"`
  in a check, `unmet "why"` for a question it could not ask, both a NOTE only when run by hand);
- what only a human can judge is a `MANUAL` line, so the table says "not verified" instead of counting it as PASS;
- a **setting only the owner can grant** is a NOTE that names where to grant it, never a FAIL: the battery exemption
  (performance and power › background & power) and notification access (notifications › the phone's notification
  access) are the phone's, not the build's — and the 1.0 bar asks the *app* to offer them and to say when they are
  missing, which is what item b and `devices/f-listener` do assert.

The 1.0 gate covers 18 areas. Run `all.sh` with both Turnip and the Qualcomm driver. Browser startup,
hardware video playback (including the first second), audio, input, storage and desktop lifecycle remain in scope.
The `composite` row runs `steamui-check.sh --desktop-only` for transparent windows, resizing and fullscreen
without inspecting a Steam client. Display item k checks Vulkan presentation and the zink OpenGL context.
`install-check.sh` and `macshare-check.sh` need adb and an APK or a Mac, so the gate lists them as MANUAL
and `host.sh` runs them (`--install`, `--macshare`).

Steam and games have their own validation phase after 1.0. Keep `steam-check.sh`, the full `steamui-check.sh`
and the full `gpu-extensions-check.sh` for that phase. No Steam account, game or Proton installation is
required for 1.0. Keep reports from earlier candidates intact when comparing results.

`check-need.sh` checks the published core version. `verdicts-selftest.sh` tests sign-off handling without a phone.
`xprobe.py` is the probe the input and device checks share.

## host.sh

```
linux/check/host.sh                    # the reads, and lifecycle a-i on the phone
linux/check/host.sh --soak 60          # and lifecycle g: an hour in the background
linux/check/host.sh --install          # and install-check.sh --fresh (deletes the installed system)
linux/check/host.sh --macshare         # and macshare-check.sh (a human drives the Mac meanwhile)
XDESK_SERIAL=192.168.1.9:5555 linux/check/host.sh
```

It reads only (`dumpsys`, `logcat`, `pidof`, `ps`, `settings get`, `device_config get`), and changes nothing on the
phone — except the items about the app's own processes, which start, home, sleep, kill, stop and relaunch xdesx, as
`lifecycle-check.sh` says in its own header. `--install` is the one exception and is therefore never the default: it
uninstalls the app and the system.

The report reaches the guest with `adb forward tcp:18223 tcp:8223` (made by the script) and `ssh` as
`xdesk@127.0.0.1` with `XDESK_SSH_KEY` (default `~/.ssh/xdesk-guest`); `XDESK_SSH` and `XDESK_SSH_USER` name another
address and login. Without a key the report is still written here and the exact `ssh` line to copy it prints.

The beta the report is for is the app's own `versionName` (or `--beta`). Then, in the desktop's terminal:

```
linux/check/all.sh --beta 0.3.8-beta.46
```

The `MANUAL` items whose key the report answers show as READ, and what is left is a human's: a picture's colour, a
sound by ear, a gesture, a screencap's corners, the soak, a plugged-in monitor. Those are signed in
`~/.config/xdesk/gate-signoff`, and the gate exits 0 once every one of them is signed or read.

`corners-check.sh` reads the panel's state, so it asserts the two links between Android's rounded corners and the
panel's ends (published, and 0 off the phone's own screen); the ends themselves are the app's own log line
(`corners/ends`, read by `host.sh`), and whether the icons actually clear the corners is `corners/icons` — a screencap
the margin is applied inside the panel plugin for, which the guest cannot see.

`media-check.sh` is the one check whose browsers run headless: it needs no display, only the session's environment
(`/tmp/xdesk-env`), so it says what Chrome and Firefox *see* of the phone's microphone and cameras — the Pulse source,
the cameras as V4L2 devices of the guest (the sysfs entries, `/dev/video0`, `v4l2-ctl` and `ffmpeg -f v4l2`), and each
browser's own device list - over SSH as well as in the desktop.

The 1.0 bar asks for both Vulkan drivers and an external display, so the gate has to be run once in a plain session and
once in a vendor one (`XDESK_VENDOR_VULKAN=1`), with a monitor plugged in, to reach exit 0.
