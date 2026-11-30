# Measuring the Chrome path

Use a dedicated Chrome profile and a loopback CDP endpoint. Record the browser version, renderer, X11 drawable extent, WebGL viewport, display refresh, orientation, power and temperature. Keep the same Aquarium assets, camera settings, output size and window state. Alternate run order. The Android Chromium build may also differ from Ubuntu Chrome.

On the test host, forward the dedicated endpoint, open the local Aquarium page with numFish=20000, canvasWidth=1024, canvasHeight=1024 and fitWindow=false. Run:

```sh
python3 capture.py 43872 trace.json > sample.json
python3 chrome-trace.py trace.json > stages.json
```

The capture requires Python websocket-client. It reloads the Aquarium tab, warms up for ten seconds, captures twenty seconds, removes its instrumentation and reloads. Capture a second run without tracing to check measurement overhead. GPU timer results are available only when the WebGL implementation exposes the disjoint-timer extension. Sampling includes commands in the instrumented animation callback; downstream Viz, X11 and display work need separate measurements. Callback wall time includes waits. Thread CPU values are reported only for events providing thread duration, and nested event totals cannot be added together.

Compare Ubuntu ANGLE/Vulkan on Turnip and Qualcomm, then ANGLE/OpenGL via Zink where output is correct. Compare Android Chrome at the same resolution with the same trace. Look at renderer main-thread submission, GPU-process command handling, frame completion and X Present idle. A long submit call alone does not establish CPU saturation. Compare warm-frame medians and tails across runs before changing synchronization.

## Hardware video import

Build the optional diagnostic on Ubuntu with the GBM development headers:

```sh
cc -O2 -Wall -Wextra -fPIC -shared gbm-import.c -ldl -o gbm-import.so
```

For a dedicated Chrome video test, prepend the absolute probe path to LD_PRELOAD after configuring the VA and graphics paths. It reports failed GBM imports with their format, modifier, usage, strides and offsets, and preserves the original result and errno. A caller resolving GBM symbols directly from a library handle can bypass a preload. In that case instrument the library itself. Cross-check Chrome's per-player decoder name with Android MediaCodec and displayed frame count. Successful VA initialization alone does not prove that a frame can be presented.
