# The phone's cameras in the built-in Ubuntu

`xdesk-camera.c` publishes two PipeWire nodes, **Phone back camera** and **Phone front camera** (`Video/Source`,
`media.role=Camera`; the front one has the higher priority, so it is the default). XDesk's `LinuxCamera.java` opens a
camera only while a Linux program streams it. The protocol is described at the top of `xdesk-camera.c`. CI builds the
publisher (`release.yml`, job `guest-caret`), and the app writes it to `/usr/local/bin/xdesk-camera`.
`xdesk-session --audio` starts it after PipeWire.

Formats: NV12, I420 and YUY2 at 1280x720 and 640x480, 30 fps, each offered as fixed values. Pictures of any other
shape are fitted with black bars. They are turned upright for the way the phone's screen is turned when the frame is
taken.

## Programs

- **Chrome / Chromium**: use the camera portal (xdg-desktop-portal; its gtk backend provides the Access part it
  needs) with `--enable-features=WebRtcPipeWireCamera`, which xdesk-session adds to every flag set it writes.
- **Firefox**: uses the camera portal too. xdesk-session sets `media.webrtc.camera.allow-pipewire` when it finds a
  Firefox under /usr/lib or /opt. Firefox is not in the image, so this is untested.
- **V4L2 programs** (best effort): only through `pw-v4l2 <program>`. pw-v4l2 opens `/dev/video0` and up, so a program
  that tries those names works with the default format: `pw-v4l2 ffmpeg -f v4l2 -i /dev/video0 …` was tested with no
  `-input_format`. A program that lists `/dev` to find cameras (as `v4l2-ctl --list-devices` does) finds nothing,
  because the guest's `/dev` is Android's and cannot be listed. There is no `/dev/video*` node for programs that run
  without the preload.

## Testing without the app

`fake-phone.py SOCKET ROTATION` stands in for XDesk and sends an NV21 test pattern whose top-left is white and
top-right red. In an isolated PipeWire (a private `XDG_RUNTIME_DIR`, `XDG_STATE_HOME`, and a `PIPEWIRE_CONFIG_DIR`
holding copies of `/usr/share/pipewire/*.conf`, so XDesk's FIFOs are not touched):

    pipewire & wireplumber & ./xdesk-camera $XDG_RUNTIME_DIR/cam.sock &
    python3 fake-phone.py $XDG_RUNTIME_DIR/cam.sock 90 &
    pw-v4l2 ffmpeg -f v4l2 -i /dev/video0 -frames:v 1 -update 1 one.png

`webcam-test.html` lists the cameras, opens the default one and shows it.
