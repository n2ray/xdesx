# The phone's cameras in the built-in Ubuntu

The cameras are **V4L2 capture devices** of the guest: `/dev/video0`, `/dev/video1`, … one per camera the phone has.
Chrome, Firefox, OBS, cheese and `ffmpeg -f v4l2` open them the way they open any webcam — no flag, no preload, no
per-program configuration.

Two halves, and neither knows V4L2 in the other's place:

- **Burrow** (`src/video.c` of n2ray/burrow) makes the node look like one: it is in `/dev`'s listing, `stat()` calls
  it a character device of the video major (81), an open is answered with a memfd that is the device's buffer ring,
  and every ioctl of type `'V'` goes to the camera service instead of the kernel. `mmap()` and `poll()` are the
  kernel's own, and `VIDIOC_DQBUF` is where a program waits for a frame, as it would with a camera.
- **`xdesx-camera.c`** (this directory) answers that V4L2 — which cameras exist, their names, formats and sizes, the
  buffers, the frames — and owns the phone: it connects to xdesx (`LinuxCamera.java`) at `/tmp/xdesx-camera.sock`,
  says `start` only while a program streams a node, and copies the frames the app produces into the ring. Burrow
  reaches it at `/tmp/xdesx-video.sock`. Both protocols are documented at the top of `xdesx-camera.c`.

The whole chain: `Burrow --RPC-- xdesx-camera --socket-- xdesx -- CameraManager -- Android`.

## Which cameras

Enumerated on the phone at run time, by xdesx: `CameraManager.getCameraIdList()`, and the availability callback for
one plugged in or out while the desktop runs. One node per camera, in the phone's own order, named by its facing:

| facing   | name                   |
|----------|------------------------|
| back     | Phone back camera      |
| front    | Phone front camera     |
| external | USB camera             |

Cameras that share a facing are numbered (`Phone back camera 1`, `Phone back camera 2`). A phone with one camera,
three, or a USB camera on a hub works alike; a phone with none shows the guest no `/dev/video*` at all. Each camera's
sizes come from its own `StreamConfigurationMap`, up to 1080p, with 1280x720 first when it has it.

`/sys/class/video4linux` is written by xdesx too (one entry per camera, with the kernel's `name`, `index`, `dev`,
`uevent` and `subsystem`) and bound there by the session, for the tools that enumerate by sysfs; `xdesx-camera` also
writes the udev properties (`/run/udev/data/c81:N`: `ID_V4L_CAPABILITIES=:capture:`) for the ones that enumerate by
udev — GStreamer's device provider, PipeWire's v4l2 monitor. And `/sys/dev/char/81:N` names each camera by the number
`stat()` gives its node, which is how a program that already holds one finds out what it is: `v4l2-ctl` reads
`/sys/dev/char/<major>:<minor>/uevent` before it will say anything about a device at all (libmedia_dev's
`mi_media_detect_type`), and so do libv4l's and udev's lookups. That link lives in the session's one `/sys/dev/char`,
beside the GPU's `226:128` (`CharTree.java`), because a Burrow binding's guest path cannot hold the `':'` the names
have. `/dev`'s own listing gets the nodes from Burrow: Android
lets no program read `/dev` (it is the phone's own `/dev`, bound in), so Burrow serves the listing there — the rootfs's
empty `/dev` with the nodes added — and `stat()`, `access()`, `open()` and `getdents64()` of a node answer alike, under
every spelling of the directory a program uses (`/dev`, `/dev/` — which is what a shell's glob of `/dev/video*` opens —
and `/dev/.`).

One stream is one open: the camera is opened when a program starts streaming a node and closed when it stops, and the
app's camera list is rebuilt only when the phone's cameras change — Android's availability callback also fires for our
own open, and rebuilding it there closed and reopened the camera under a running stream.

A session (the state of one program's open node: format, buffers, ring) is freed when the program is done with its
descriptor: `open()` answers with the ring's memfd, so once the program has closed it the ring is in no process's
`/proc` any more, and the next `open()` that needs the room lets those go (`reap()`, at most `MAX_SESSIONS` at a
time). A browser's enumeration opens every camera and closes it again on every pass, and the session a program *is*
using must never be handed to another open: its `S_FMT`/`STREAMON` would then answer for a different camera — which
is how a browser ends up opening one camera for both of its listed devices.

Formats: **NV12** and **YUYV**, the two a browser takes without converting, at 30 fps. A size the camera does not
have is made by fitting the picture into it with black bars; the picture is turned upright for the way the phone's
screen is turned when the frame is taken, and the camera writes to the GPU when it can (`CameraGl`), so the HAL does
no CPU conversion. A program that asks for another format is told `EINVAL` rather than given a substitute — Firefox
builds its list of a camera's sizes and formats out of `VIDIOC_TRY_FMT` and takes any size that comes back as one the
camera has — and `TRY_FMT` answers the request itself, not the format a stream is set to.

Each camera answers with its own `bus_info` (`xdesx:0`, `xdesx:1`): it is the id a program knows a camera by, and
Firefox uses it as the device's unique id — two cameras that answer with the same one are one camera to it.

`VIDIOC_DQBUF` answers the frame's `sequence` and `timestamp` (the kernel's monotonic clock, named in the buffer's
flags), as a camera's driver does: a program that records frames builds the file's timing out of them, and ffmpeg —
which reads the timestamp, and with every frame at zero takes them all for the first one — drops the rest otherwise.

## Programs

- **Chrome / Chromium**: enumerates `/dev` (media/capture/video/linux), so the nodes come from Burrow's listing;
  nothing to enable. `xdesx-session` passes `--no-sandbox` alone.
- **Firefox**: same path (libwebrtc's V4L2 capture); nothing to enable.
- **OBS, cheese, `ffmpeg -f v4l2 -i /dev/video0 …`, `v4l2-ctl`**: open the node directly.
- One program streams a camera at a time (`VIDIOC_STREAMON` on a camera another program streams is `EBUSY`, as with a
  camera of its own). The camera is off whenever nothing streams.

What the device tells the app — `start <node> <w> <h> <format>`, `stop <node>` — it writes to its own log as well
(`/tmp/xdesx-camera.log`, as `xdesx-session` starts it): which camera a program opened is the first thing to look at
when a browser will not use one of the cameras it lists, and the app's log is the phone's, not the session's.

## Testing without the app

`fake-phone.py SOCKET ROTATION [WIDTH HEIGHT]` stands in for xdesx: it announces two cameras and sends an NV21 test
pattern whose top-left quarter is white and top-right red. In the guest, with the service started by the session:

    python3 fake-phone.py /tmp/xdesx-camera.sock 90 &
    ffmpeg -f v4l2 -i /dev/video0 -frames:v 1 -update 1 one.png

Burrow's own test of this is `tests/v4l2/` in the Burrow tree: `lab.sh` runs the real `xdesx-camera` against
`phone.py` (a fake phone) and a V4L2 client through Burrow, on the arm64 Linux VM, and checks the listing, `stat()`,
every call Chrome makes, both ways the app sends frames, a second streamer, and a camera plugged in mid-session.

`webcam-test.html` lists the cameras and shows one, in a browser.
