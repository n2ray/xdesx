# xdesx 1.0.1-beta.2

Install both signed test APKs over the existing installations on the phone and Android receiver.
Use a trusted LAN. If Android rejects an update, keep the old installation and check its signature.

- Video continues over TCP while the receiver verifies a UDP path. After a fallback the phone
  probes again with exponential backoff. Audio and input stay on TCP.
- The receiver asks for a fresh key frame before giving up. It distinguishes missing packets,
  incomplete frames and decoder starvation. Repeated gaps or decoder rejections reduce bitrate.
- On Android 14+ phones, compatible high-refresh displays can request up to 120 fps for H.264.
  The normal target remains 60 fps. Display, codec, Wi-Fi and content all affect actual results.
- Run `adb logcat -s XdesxWireless:I` on the phone. Check the receiver version, transport,
  decoder output fps, queue-to-output times and UDP recovery counters. These measurements do
  not include panel scanout or end-to-end input latency.

For verification, compare the same moving content on both builds, then block and restore UDP.
Check that audio and TCP video continue while probes fail and UDP resumes with a new offer ID.
