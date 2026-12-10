# linux/check — the acceptance checks and the gate

Each `*-check.sh` is one area's must-haves of the 1.0 bar: it prints `PASS`/`FAIL`/`NOTE` per item, `MANUAL` for what
only a human (or adb from a computer) can judge, and exits non-zero on FAIL.

- `all.sh` — the gate. It installs the test tools its areas need (one list at the top, apt, recorded in
  `~/.xdesk-test-pkgs`), stops if a tool is still missing, makes the video areas' test assets (`~/cbt/v.mp4`,
  `~/cbt/t.html`), then runs every area under a timeout and prints one table: check / PASS, FAIL or MANUAL / the first
  FAIL line. The full log is `~/xdesk-gate-<time>.log`. `--long` adds audio's ten-minute load test and lifecycle's
  one-hour soak; `XDESK_CHECK_TIMEOUT` is the seconds one area gets (400 by default, 1800 with `--long`).

Exit status: `0` every area held and nothing is left to a human; `1` an area failed (or the tools did, before any area
ran); `3` every automated assertion held but something is still unverified — a MANUAL item (a picture's colour, sound
by ear, a monitor that was not plugged in, the other session kind, a Mac at the other end, an APK install). Treat 3 as
"not green yet", never as a pass: a gate that passes without testing is no gate.

What the areas assert, and the two rules they follow:

- a tool the check needs is installed by `all.sh`, and its absence is a FAIL, never a silent NOTE (`need <cmd> "why"`
  in a check, `unmet "why"` for a question it could not ask, both a NOTE only when run by hand);
- what only a human can judge is a `MANUAL` line, so the table says "not verified" instead of counting it as PASS.

The areas are `browsers-check.sh`, `media-check.sh`, `display-check.sh`, `../hwvideo/phone-check.sh`, `network-check.sh`,
`storage-check.sh`, `input-check.sh`, `devices-check.sh`, `corners-check.sh`, `burrow-check.sh`, `audio-check.sh`,
`lifecycle-check.sh`, `steam-check.sh` and `steamui-check.sh`. `install-check.sh` and `macshare-check.sh` need adb and an APK or a Mac, so the
gate lists them as MANUAL; run them by hand where they apply. `check-need.sh` compares the app's NEED with xdesk-core
(also in CI), and `xprobe.py` is the probe the input and device checks share.

`corners-check.sh` reads the panel's state, so it asserts the two links between Android's rounded corners and the
panel's ends (published, and 0 off the phone's own screen); whether the icons actually clear the corners is a MANUAL
screencap item - the margin is applied inside the panel plugin, which the guest cannot see.

`media-check.sh` is the one check whose browsers run headless: it needs no display, only the session's environment
(`/tmp/xdesk-env`), so it says what Chrome and Firefox *see* of the phone's microphone and cameras - the Pulse source,
the cameras as V4L2 devices of the guest (the sysfs entries, `/dev/video0`, `v4l2-ctl` and `ffmpeg -f v4l2`), and each
browser's own device list - over SSH as well as in the desktop.

The 1.0 bar asks for both Vulkan drivers and an external display, so the gate has to be run once in a plain session and
once in a vendor one (`XDESX_VENDOR_VULKAN=1`), with a monitor plugged in, to reach exit 0.
