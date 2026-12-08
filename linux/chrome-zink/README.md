# Chrome's private GL stack (vendor Vulkan experiment)

Hardware video decoding is no longer configured here: it is the system's, for every program, and lives in
[`linux/hwvideo`](../hwvideo/README.md) (a libdrm that knows the phone's GPU node, the VA-API driver in libva's own
directory) and in the X server's DRI3 `BuffersFromPixmap`. What used to be in this directory for Chrome only - a DRI3
pixmap rewriter (`dri3.cc`), a CPU texture upload in place of GLX's (`glx.cc`), the private VA facade (`va.cc`) and the
launcher script that preloaded them (`chrome-zink.sh`, xdesk-core 14 and earlier) - is gone with xdesk-core 15: plain
Chrome, with `--no-sandbox` and nothing else, decodes and presents on the phone's decoder through the system's stack.

What remains is the Qualcomm Vulkan/vendor path, still an experiment behind `XDESX_VENDOR_VULKAN=1`:

- `external-video/` - the phone's VA-API driver: the Mesa termuxva build the GPU bundle carries as `video/backend/`
  (`external-video/README.md`);
- `build-kopper.sh` - builds the private GLX (Kopper) library and, in bundle mode, the private Gallium/Vulkan libraries
  that the APK's GPU bundle carries;
- `vendor-glx.patch`, `vendor-video-fence.patch` - the two changes those builds need in Mesa.

The measurements that the system's stack has to match (Xiaomi 15 Ultra, Adreno 830, 1920×1080 60 fps H.264 while a
2560×1600 WebGL page runs, xdesk-core 14's private path): 4/900 dropped frames over 15 s, 47 % of a core for Chrome,
all four codecs; software decoding was 311/902 with 84 % of a core on VP9. `chrome://gpu` read "Video Decode:
Hardware accelerated" and Chrome reported `VaapiVideoDecoder`.
