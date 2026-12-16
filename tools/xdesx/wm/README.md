# xdesx experimental window manager

The 1.1.0 beta on `glx` includes the 1.0.3 release (`8c7884c1`). The desktop still uses the same X server, panel and Ubuntu app session. Default launches keep the existing window manager. These opt-in modes share the current single Android output.

| Contents of the one-shot marker | Session | Display |
| --- | --- | --- |
| File absent | Existing desktop | xfwm4 with its usual compositor |
| Empty file | P1 window policy | xdesx-wm alone. Transparent popups may appear black |
| `layers` | P2 window policy and reference compositor | xdesx-wm with independent X Composite images presented together through XRender |

## Run the host checks

From the repository root, use a C11 compiler, Python 3, Xvfb, xauth, libX11 and the development libraries for XTest, XComposite, XDamage, XFixes, XRender and Xext. The Linux path uses pkg-config. The macOS path supports XQuartz under `/opt/X11`. XTest is only linked into the host test client.

```sh
sh tools/xdesx/test-wm.sh
python3 tools/xdesx/test-wm-session.py
sh lorie-app/src/test/lifecycle/run.sh
```

The first command runs the state replay, checks the SurfaceControl receiver with simulated Android callbacks, then starts a private Xvfb with temporary authorization. It tests WM policy and compares independent window pixels with final screen pixels, including fully covered redraws, transparency, Shape bounding regions, wallpaper changes and click-through. The second runs the production session shell with substitute processes in temporary directories, including a failed handshake and a hung manager. The last runs JVM tests for desktop ownership. These checks do not require a phone.

On Linux with GTK 3, xvfb-run and dbus-run-session, run `bash tools/xdesx/wm/test-gtk.sh` as well. Two GTK drawing areas exercise full occlusion, partial repaint, move, resize and hide/show. The test retains an old named pixmap to confirm a new buffer replaced it.

## Opt in for one desktop start

The desktop packaging task compiles `main.c`, `layers.c` and the Android-only `probe-ahb.c` for the same arm64 Bionic runtime as the panel. Its runtime link is `bin/xdesx-wm` → `libxdwm.so`. Use a development build containing both the binary and the updated session script.

For a one-time layers trial, use the switch in Settings → About & Diagnostics. Save your work, exit the desktop and open it again.

For manual testing with the desktop stopped, create `files/xd/run/xdesx-wm-once` in the application's private data directory, with the contents listed above. This is a developer control. An ordinary Ubuntu terminal has a different working directory. Delete the file to cancel the request before launch.

1. The desktop shell acquires its existing session lock and starts X and D-Bus. A duplicate launcher cannot consume the request.
2. The shell consumes the marker before starting the trial. The WM claims root redirection, adopts existing windows and publishes its EWMH properties before it acknowledges readiness on fd 3.
3. If startup fails, reports a malformed response or times out after about two seconds, the shell reaps the trial process before starting the usual manager. A successful start launches just one panel and one WM. A layers trial also requires ownership of the compositor selection and successful manual redirection. If another compositor later claims the selection, xdesx yields the overlay and keeps the P1 manager and applications alive.
4. The next desktop start uses the default manager. There is no live replacement after the trial has acknowledged readiness. If the trial fails later, save any work you can before ending the desktop. Ending a desktop closes its windows.

## Contract and limits

| Area | Implemented | Still to validate or build |
| --- | --- | --- |
| Identity | Session, creation serial and XID identify a client. Transient parents and interactive operations refer to that key. | Per-output and buffer generations when the presentation bridge is added. |
| Window policy | One workspace, existing-window adoption, requested geometry, stacking, activation, minimize/restore, maximization and fullscreen. | Placement history, modal groups, panel-specific rules and migration across displays. |
| Interaction | First-click replay, WM_TAKE_FOCUS, WM_DELETE_WINDOW, EWMH move/resize by keyboard or pointer. Arrows adjust by 10 px before size hints. Enter accepts and Escape cancels. | Server-side frames, global shortcuts, IME integration and full Android/remote input parity. |
| Panel | Client lists, active window, allowed actions, dock struts and a single work area. | Actual packaged panel and Chrome on the target device. Xvfb uses a synthetic dock and client-side shadow extents. |
| Display | The P2 preview includes ordinary windows and override-redirect menus in stacking order. The latter stay outside the task list. | Per-window Android presentation, scaling across outputs and hardware performance. |

For the first device session, verify all three desktop startup modes, then a terminal and a browser together. Check real menu activation, focus, fullscreen restore, the panel and teardown. Keep the trial opt-in until transparent windows and output recovery work. Use the existing [window checks](../../../linux/check/window-check.sh) for actual browser geometry and the [lifecycle checks](../../../linux/check/lifecycle-check.sh) for process ownership.

## What the preview proves

The manager tracks each mapped InputOutput window with a named pixmap, a picture and a Damage subscription. Pure moves reuse the source image. Resizes and remaps replace it, and stale damage events must match the new resource pair to be accepted. The reference renderer restores the previous and current window bounds, composites into a clipped canvas, then copies the dirty region to an input-transparent X overlay. A single X connection orders rendering and resource release. Android layers need their own acquire and release fences.

The preview does not export application content outside that X session. It is a correctness reference. Its frame rate cannot predict the cost of the future SurfaceControl path.

## Android buffer check

The separate `--probe-ahb` invocation is for the host runtime of an **already running layers trial**. From the application's private `files/xd` directory under the same app UID, use the same environment as the packaged X clients.

```sh
DISPLAY=:19 TMPDIR="$PWD/tmp" LD_LIBRARY_PATH="$PWD/lib" ./bin/xdesx-wm --probe-ahb
```

This separate client creates two small off-screen test windows, submits their 24-bit RGB and 32-bit ARGB patterns to one Android-owned RGBA image through lorie's private DRI3 import, requests its completion fence, then checks channel order, alpha and orientation. It reads only the diagnostic image. The test fails if either format or the second write differs. Passing this probe would establish the copy path on that device. The [GLX prototype](../../glx-present/README.md) remains the reference for presenting Android buffers to a child SurfaceControl and waiting for consumer release. The diagnostic does not establish zero-copy, compositor timing or power consumption.


## P3 Android layer test

During a layers trial, use the Android layer test in Settings → About & Diagnostics. The panel starts a separate `xdesx-wm --probe-surface` process with the current session environment. It first runs the RGB and ARGB calibration above. It then draws three test windows off-screen and copies their named pixmaps into two sets of three 160 × 96 RGBA buffers. Only the small calibration target is read back. No application pixels are sampled.

The client connects to the existing random same-UID menu socket. A versioned request and a ready byte separate the text protocol from the six handle transfers. The app binds to the current LorieView output, including a redirected phone surface. A worker submits one transaction for all three children per frame. The producer waits for the X copy before notifying the worker. After Android completes frame n, the worker waits for the previous release fences before allowing the producer to write slot (n + 1) % 2. A late callback only owns its receipt. A change of output or session closes the test channel. The worker hides and detaches the children before the final acknowledgement.

Check the two animated blue and green rectangles, translucent amber popup, white upper-left marks and complete disappearance after 60 frames. Check the physical display again after unplugging mid-test and reopening the desktop. A completed transaction cannot verify visible pixels. The diagnostic is paced for inspection. It does not substitute for redirecting arbitrary applications, preserving the cursor over them, or measuring external-display performance.

The host suite checks all 2,764,800 source pixels. The simulated receiver tests socket ordering, delayed and missing releases, incorrect buffer dimensions, incomplete layer creation, disconnects, resize, invalid frames, incomplete stats and a callback following timeout. It does not emulate Android's graphics driver.
