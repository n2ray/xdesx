# Embedded Moonlight media integration

Xdesx uses the Moonlight media plane inside its own paired display session.
These parts are distributed under GPL-3.0 with the application. Changes dated 2026-12-14.

* [Moonlight Host Android](https://github.com/rasulnurmamedow/moonlight-host-android/tree/711fd6670c7957634a9e5f63721e464c036d4929) by Rasul Nurmamedow. MoonlightSender extracts MoonlightSession.sendFrame for pre-encoded input. VideoFec, OpusEncoderJni and their JNI implementations are from that tree. Xdesx adds bounds checks, a per-path envelope and original timestamps.
* [Moonlight Common C](https://github.com/moonlight-stream/moonlight-common-c/tree/268247a0165e806bfd842b4adb2442b269213e04) by Moonlight contributors. RtpVideoQueue.c and .h, packet structures from Video.h and stats from Limelight.h. The per-queue callback delivers complete payloads to Xdesx for authentication. Xdesx counts repaired shards, validates packet geometry, handles gaps via IDR requests and replaces global session dependencies with a per-path adapter.
* [Moonlight Android](https://github.com/moonlight-stream/moonlight-android/tree/b33c5453ca91370e2802d8596dc24543fadcc672) by Moonlight contributors. Receiver MoonlightCodec and Video.Output adapt the vendor options from MediaCodecHelper and the latest-frame path from MediaCodecDecoderRenderer with a bounded drain and fallback.
* [nanors](https://github.com/sleepybishop/nanors/tree/a9b1636f9c98dbfdd0daeaf6982ccd24d1c30f29), MIT, and [libopus](https://github.com/xiph/opus/tree/ddbe48383984d56acd9e1ab6a090c54ca6b735a6), BSD, are pinned submodules. Licenses are packaged under assets/licenses in both apps.

Source and build scripts are in [n2ray/xdesx](https://github.com/n2ray/xdesx). Check out the matching release branch and run `git submodule update --init --recursive` before building. Run `sh moonlight/check.sh` with CMake and a JDK to exercise the production JNI media path.
