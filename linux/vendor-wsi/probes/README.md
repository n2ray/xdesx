# Measuring the Chrome path

Use a dedicated Chrome profile and a loopback CDP endpoint. Record the browser version, renderer, X11 drawable extent, WebGL viewport, display refresh, orientation, power and temperature. Keep the same Aquarium assets, camera settings, output size and window state. Alternate run order. The Android Chromium build may also differ from Ubuntu Chrome.

On the test host, forward the dedicated endpoint, open the local Aquarium page with numFish=20000, canvasWidth=1024, canvasHeight=1024 and fitWindow=false. Run:

```sh
python3 capture.py 43872 trace.json > sample.json
python3 chrome-trace.py trace.json > stages.json
```

The capture requires Python websocket-client. It reloads the Aquarium tab, warms up for ten seconds, captures twenty seconds, removes its instrumentation and reloads. Capture a second run without tracing to check measurement overhead. GPU timer results are available only when the WebGL implementation exposes the disjoint-timer extension. Sampling includes commands in the instrumented animation callback; downstream Viz, X11 and display work need separate measurements. Callback wall time includes waits. Thread CPU values are reported only for events providing thread duration, and nested event totals cannot be added together.

Compare Ubuntu ANGLE/Vulkan on Turnip and Qualcomm, then ANGLE/OpenGL via Zink where output is correct. Compare Android Chrome at the same resolution with the same trace. Look at renderer main-thread submission, GPU-process command handling, frame completion and X Present idle. A long submit call alone does not establish CPU saturation. Compare warm-frame medians and tails across runs before changing synchronization.

## X11 presentation, one client, every wait bounded

`present-probe.c` asks the X11 side of the same stack a game uses: does a Vulkan client get a surface, a swapchain
and its images back, under whichever driver and layers the session has. It asks the way DXVK (v3.1.x) does -
`minImageCount + 1` images, FIFO, colour-attachment and transfer-destination usage, a `VkPresentIdKHR` per present, a
`VkSwapchainPresentFenceInfoKHR` present fence, `vkWaitForPresentKHR` afterwards, and `vkAcquireNextImageKHR` for the
next image - so a path that works for a browser's GL client but not for a game shows up here.

Every wait it makes has a timeout, and the verdict says which one expired: `acquire` (the swapchain stopped handing
images back, i.e. a presented image whose `PresentIdleNotify` never came), `fence` (the present fence never
signalled), `present_wait` (the present id was never delivered), `gpu` (the submit fence never signalled), `pixels`
(the last frame never reached the window). Nothing hangs: a stall is a FAIL line and an exit code.

Build it on the phone - the image has `libvulkan1`, not `libvulkan-dev`, so the Khronos headers go in a directory of
their own (round 103 used `~/cbt/r103/inc/vulkan`, `vulkan_xlib.h` included):

```sh
gcc -O2 -Wall -Wextra -Wno-missing-field-initializers -std=gnu11 -I ~/cbt/r103/inc \
    -o present-probe present-probe.c -l:libvulkan.so.1 -lX11
./present-probe --frames 300          # a visible 320x200 window at 48,48
./present-probe --frames 300 --unmapped   # into a window the server never maps
./present-probe --frames 300 --size 2560x1600   # the swapchain a fullscreen game gets
```

`--unmapped` is not a curiosity: Unity creates its swapchain before it maps its window, and an X11 Present into a
window with nothing on screen is the one case where the server has no copy to make.

`--size` is the other half of the same question (round 105): a fullscreen game's four swapchain images are four
AHardwareBuffers the size of the screen, and the vendor path allocates, imports and X-server-composites each one. At
320x200 that path is measured on 256 kB per image instead of 16 MB (`xdesx-ahb: attach 2560x1600` in the client's
stderr is that allocation). Nothing about the GPU work changes with the size, so a verdict that differs from the small
run is the allocation, not the present.

## Hardware video import

Build the optional diagnostic on Ubuntu with the GBM development headers:

```sh
cc -O2 -Wall -Wextra -fPIC -shared gbm-import.c -ldl -o gbm-import.so
```

For a dedicated Chrome video test, prepend the absolute probe path to LD_PRELOAD after configuring the VA and graphics paths. It reports failed GBM imports with their format, modifier, usage, strides and offsets, and preserves the original result and errno. A caller resolving GBM symbols directly from a library handle can bypass a preload. In that case instrument the library itself. Cross-check Chrome's per-player decoder name with Android MediaCodec and displayed frame count. Successful VA initialization alone does not prove that a frame can be presented.
