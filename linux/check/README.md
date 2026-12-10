# linux/check — the acceptance checks

Each `*-check.sh` is one area's must-haves of the 1.0 bar: it prints PASS/FAIL/NOTE per item and exits non-zero on FAIL,
in the desktop's own terminal or over SSH (`lifecycle-check.sh --guest` for the guest side only).

- `all.sh` — the whole suite as one command: browsers, media, display, video, network, storage, input, devices, Burrow,
  audio, lifecycle `--guest`, in that order, each under a timeout, then one table of check / PASS or FAIL / the first
  FAIL line of a failing area. The full log is `~/xdesk-check-<time>.log`; it exits non-zero when any area failed.
  `XDESK_CHECK_TIMEOUT` is the seconds one area gets (400 by default).

The areas are `browsers-check.sh`, `media-check.sh`, `display-check.sh`, `../hwvideo/phone-check.sh`, `network-check.sh`,
`storage-check.sh`, `input-check.sh`, `devices-check.sh`, `burrow-check.sh`, `audio-check.sh`, `lifecycle-check.sh` and
`steam-check.sh`; `install-check.sh` and `macshare-check.sh` are run by hand where they apply, `check-need.sh` compares the
app's NEED with xdesk-core (also in CI), and `xprobe.py` is the probe they share.

`media-check.sh` is the one check whose browsers run headless: it needs no display, only the session's environment
(`/tmp/xdesk-env`), so it says what Chrome and Firefox *see* of the phone's microphone and cameras - the Pulse source,
the cameras as V4L2 devices of the guest (the sysfs entries, `/dev/video0`, `v4l2-ctl` and `ffmpeg -f v4l2`), and each
browser's own device list - over SSH as well as in the desktop.
