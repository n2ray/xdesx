# xdesx window manager

The 1.1.0 beta on `glx` includes the 1.0.3 release (`8c7884c1`). The desktop still uses the same X server, panel and Ubuntu app session. Default launches keep the existing window manager. The one-session trial starts with an XRender fallback while the Android output is being acquired.

| Startup choice | Session | Display |
| --- | --- | --- |
| No preference | Existing desktop | xfwm4 with its usual compositor |
| Empty run/xdesx-wm-once | P1 window policy | xdesx-wm alone. Transparent popups may appear black |
| `layers` in run/xdesx-wm-once or config/xdesx-wm | New desktop | xdesx-wm with per-window Android layers or the XRender fallback |
| `layers` in config/verified-&lt;digest&gt; of the connected wired output, no other preference | New desktop | The same |

## Run the host checks

From the repository root, use a C11 compiler, Python 3, Xvfb, xauth, libX11 and the development libraries for XTest, XComposite, XDamage, XFixes, XRender and Xext. The Linux path uses pkg-config. The macOS path supports XQuartz under `/opt/X11`. XTest is only linked into the host test client.

```sh
sh tools/xdesx/test-wm.sh
python3 tools/xdesx/test-wm-session.py
sh lorie-app/src/test/lifecycle/run.sh
```

The first command runs the state replay, checks the SurfaceControl receiver with simulated Android callbacks, then starts a private Xvfb with temporary authorization. It tests WM policy and compares independent window pixels with final screen pixels, including fully covered redraws, transparency, Shape bounding regions, wallpaper changes and click-through. The second runs the production session shell with substitute processes in temporary directories, including a failed handshake and a hung manager. The last runs JVM tests for desktop ownership. These checks do not require a phone.

On Linux with GTK 3, xvfb-run and dbus-run-session, run `bash tools/xdesx/wm/test-gtk.sh` as well. Two GTK drawing areas exercise full occlusion, partial repaint, move, resize and hide/show. The test retains an old named pixmap to confirm a new buffer replaced it.

## Choose a desktop

The desktop packaging task compiles `main.c`, `layers.c` and the Android-only `probe-ahb.c` for the same arm64 Bionic runtime as the panel. Its runtime link is `bin/xdesx-wm` → `libxdwm.so`. Use a development build containing both the binary and the updated session script.

Use Settings → Desktop & Windows → Window manager. The default is automatic, which is the compatible desktop until a wired display has been remembered. Choose the new desktop for one start or for every start, or remember the connected display once its layers work. Save your work, exit the desktop and open it again. The phone More menu → Desktop recovery requests XRender for this session and resets future starts to the compatible desktop without closing applications. A failure during the WM readiness handshake clears the persistent preference and starts xfwm4 after the failed process exits.

For manual testing with the desktop stopped, create `files/xd/run/xdesx-wm-once` in the application's private data directory, with the contents listed above. This is a developer control. An ordinary Ubuntu terminal has a different working directory. Delete the file to cancel the request before launch.

1. The desktop shell acquires its existing session lock and starts X and D-Bus. A duplicate launcher cannot consume the request.
2. The shell consumes the marker before starting the trial. The WM claims root redirection, adopts existing windows and publishes its EWMH properties before it acknowledges readiness on fd 3.
3. If startup fails, reports a malformed response or times out after about two seconds, the shell reaps the trial process before starting the usual manager. A successful start launches just one panel and one WM. A layers trial also requires ownership of the compositor selection and successful manual redirection. If another compositor later claims the selection, xdesx yields the overlay and keeps the P1 manager and applications alive.
4. A one-time choice returns to the default on the following start. If the manager ends after it has acknowledged readiness, the panel notices that its check window is gone and starts xfwm4 in its place. Applications keep running, minimized windows are mapped again so that xfwm4 adopts them, and a notice asks to save work. An automatic start is then blocked by `config/xdesx-wm-compat`. An explicit choice of every start is kept.

## Window behavior

The manager tracks XID, session and creation serial, transient owners, modal activation and explicit stacking. It preserves application-drawn frames and adds a title, resize targets and buttons to ordinary clients. The panel publishes scale and dark appearance, saved layout and the work area. Restoring a saved frame or fitting an oversized terminal uses client size increments. Each title is a root sibling, with its own image and no entry in the task list.

- Drag a border to preview the new size. Only release or Enter applies it. Escape dismisses the outline without resizing the application. This also applies to interactive resize requests from client-side decorations and Alt+F8. Moving a window still follows the pointer.
- On a size change the Android proxy scales its last frame once into an X background pixmap while it waits for the new display buffer. The first matching frame replaces that background. Ordinary frame updates skip the scaling path.
- Drag to the left or right edge to tile, near a corner for a quarter, or to the top to maximize. An outline shows where a release puts the window. The taskbar context menu can tile or restore a window through `_XDESX_TILE_WINDOW` (0 restores, 1 left, 2 right, 3 to 6 top left, top right, bottom left, bottom right). Super plus Left or Right tiles to a half. Up or Down then selects a quarter or returns to the half. On other windows Up maximizes and Down restores or minimizes.
- A Linux launch carries the time of the click as `_TIME` in its startup ID. If the window in use has had a key or a click more than half a second after that, the new window opens behind it and asks for attention. This compares `_NET_WM_USER_TIME` of both windows, so it only works for toolkits that set it. The same application, and differences over a minute, are not held back.
- Motion events that piled up during a move are applied as one, as they already were for a resize.
- A moved window lines up with the work area when an edge comes within 8 pixels of it at 100% scale.
- Hold Alt and drag with the left button to move a window from anywhere, or with the right button to resize its nearest corner. The WM grabs these two combinations on the root window and replays the click for fullscreen windows, panel popups and shared Macs, where Option with a click has a meaning. Android windows move and resize like any other.
- Right-click a title or press Alt+Space for the window menu, and Alt+F1 for the launcher. The WM writes `_XDESX_PANEL_REQUEST` on the root window (1 menu or 2 launcher, window, x, y) and the panel opens them. Super on its own is not taken, because a shared Mac may need it.
- A window that names no position opens centered in the work area. Further windows on the same spot step aside by a title height. A saved layout or a position the user asked for is kept.
- `_NET_WM_STATE_ABOVE` keeps a window and its dialogs over other windows, below the panel and an active fullscreen window. Use "More window actions" in the taskbar menu. Picture-in-picture windows ask for it themselves.
- Super+D, the taskbar context menu or `_NET_SHOWING_DESKTOP` minimize all application windows, then bring back exactly those. Opening a window ends the mode and leaves the others minimized.
- Alt+Tab and Alt+Shift+Tab walk through previews of the windows, most recently used first. Nothing is focused or restored before Alt is released or a preview is clicked. A minimized window shows the picture taken when it went away. Without `--layers` there are only names. Escape or a click elsewhere cancels. Alt+F4 requests close. Alt+F7 and Alt+F8 enter keyboard move and resize. Enter accepts and Escape cancels. Alt+F11 and Super+F11 toggle fullscreen. Plain F11 remains with the application.
- A new window with a `_NET_WM_USER_TIME` of zero opens behind the active one, without the focus. It gets `_NET_WM_STATE_DEMANDS_ATTENTION`, which applications can also request. The taskbar underlines such a window until it is focused. A window that states an older time still gets the focus, because the launcher does not pass startup times on.
- A close request also pings applications that support `_NET_WM_PING` and marks the window with `_XDESX_CLOSE_PENDING` until the answer. If the mark is still there after five seconds, the panel offers to end the application's X connection. That closes all its windows. A process that ignores the loss of its display keeps running.
- Android windows retain their original virtual displays, X11 proxies and native fullscreen controls. The input owner is checked across proxy connections. Stale IME connections cannot commit into a different editor. The Android image still goes through its X proxy before being presented in a window layer.
- `sh lorie-app/src/test/textbridge/run.sh` exercises the proxy input state. Actual external keyboard delivery, IME candidates, mixed native fullscreen and display hotplug still require a device. Use the existing [window checks](../../../linux/check/window-check.sh) and [lifecycle checks](../../../linux/check/lifecycle-check.sh).

## HyperOS window resize check

Open a portrait Android app in a window at 200 dpi. Start with a 606 × 648 client area, widen it to 1504 × 634 and return to 606 × 648. Repeat the round trip, including rapid changes and a pause in the wide position. Test both desktop modes. The app can be centered between bars while wide. It should fill the portrait client again, respond to clicks at both edges and leave the phone display undisturbed.

Use `adb shell dumpsys window <package>` for manual diagnosis. Match the base application on the window's virtual display. After the last resize, verify that the frame, current bounds and last reported bounds agree. In the failing case the task returned to 606 × 648 but the frame remained at `[492,0][1012,634]`. A live reader replacement should keep the output attached and commit only the target size. Check that minimizing still detaches the output and restoring resumes updates.

## What the preview proves

The manager tracks each mapped InputOutput window with a named pixmap, a picture and a Damage subscription. Pure moves reuse the source image. Resizes and remaps replace it, and stale damage events must match the new resource pair to be accepted. The reference renderer restores the previous and current window bounds, composites into a clipped canvas, then copies the dirty region to an input-transparent X overlay. A single X connection orders rendering and resource release. Android layers need their own acquire and release fences.

## Real window output

Only a layers trial may connect to the Android host on the existing same-UID menu socket. The WM sends the visible stack in bottom-to-top order. Each named pixmap generation gets a pair of reusable RGBA hardware buffers. XRender copies changed windows into the free slot, clearing the exterior of shaped windows. The worker waits for the X fence, sends buffer handles only on first use and waits for Android to release the replaced slots. At most one stack is in flight. New X events coalesce until an acknowledgement arrives. An idle desktop has no periodic IPC.

After the first acknowledged transaction the X overlay holds wallpaper only. A window covered by one opaque rectangle can leave the stack. On reveal it gets a fresh copy. The X server patch skips the synthetic CopyWindow damage on pure translations under this backend. Actual content damage still forces a copy. The cursor is an independent foreground layer. Its shape has an immutable buffer and moving it alone skips the root GL swap.

An RGB window that fills its rectangle is sent with `LIVE_OPAQUE`, so Android can leave out everything below it. Rounded or shaped windows stay translucent. The Android window hosting the desktop reports itself transparent over the picture unless a movable on-screen control is shown. Otherwise SurfaceFlinger blends that whole window on every frame. In `dumpsys SurfaceFlinger` neither it nor a fully covered base layer should be listed among the output layers.

The receiver clips to the X desktop and places windows inside the renderer viewport. Android scales those layers independently of the X renderer filter. The limit is 24 visible layers including title bars and popups with 192 MiB of producer buffer storage, including row padding. Retiring generations may temporarily hold additional memory. A failed transfer, unsupported viewport or exceeded budget restores the full XRender overlay. The host sends a readiness notification after the viewport stabilizes. A stack that exceeded the budget may retry when it shrinks. Explicit XRender selection blocks both automatic recovery paths until the user enables layers again. The panel can also retry without restarting applications.

The root property `_XDESX_LIVE_STATE` is 0 for XRender, 1 while connecting, 2 after Android acknowledgement and 3 after fallback. The WM logs submitted stacks, copied buffers, geometry-only transactions and peak bytes on disconnect. The Android log tag XDesX records frames, imports, buffer updates, peak layers, fences and memory, and file descriptors at close. Compare these with the actual on-screen image and presentation timestamps. The host checks use a mock Android consumer and replay configure-only events because stock Xvfb lacks the server patch. Device measurements are needed to verify real drag traffic and energy use.

## Android buffer check

The separate `--probe-ahb` invocation is for the host runtime of an **already running layers trial**. From the application's private `files/xd` directory under the same app UID, use the same environment as the packaged X clients.

```sh
DISPLAY=:19 TMPDIR="$PWD/tmp" LD_LIBRARY_PATH="$PWD/lib" ./bin/xdesx-wm --probe-ahb
```

This separate client creates two small off-screen test windows, submits their 24-bit RGB and 32-bit ARGB patterns to one Android-owned RGBA image through lorie's private DRI3 import, requests its completion fence, then checks channel order, alpha and orientation. It reads only the diagnostic image. The test fails if either format or the second write differs. Passing this probe would establish the copy path on that device. The [GLX prototype](../../glx-present/README.md) remains the reference for presenting Android buffers to a child SurfaceControl and waiting for consumer release. The diagnostic does not establish zero-copy, compositor timing or power consumption.


## P3 Android layer test

During a layers trial, switch to XRender and use the Android layer test in Settings → About & Diagnostics. The panel starts a separate `xdesx-wm --probe-surface` process with the current session environment. It first runs the RGB and ARGB calibration above. It then draws three test windows off-screen and copies their named pixmaps into two sets of three 160 × 96 RGBA buffers. Only the small calibration target is read back. No application pixels are sampled.

The client connects to the existing random same-UID menu socket. A versioned request and a ready byte separate the text protocol from the six handle transfers. The app binds to the current LorieView output, including a redirected phone surface. A worker submits one transaction for all three children per frame. The producer waits for the X copy before notifying the worker. After Android completes frame n, the worker waits for the previous release fences before allowing the producer to write slot (n + 1) % 2. A late callback only owns its receipt. A change of output or session closes the test channel. The worker hides and detaches the children before the final acknowledgement.

Check the two animated blue and green rectangles, translucent amber popup, white upper-left marks and complete disappearance after 60 frames. Check the physical display again after unplugging mid-test and reopening the desktop. A completed transaction cannot verify visible pixels. The diagnostic is paced for inspection. It does not substitute for redirecting arbitrary applications, preserving the cursor over them, or measuring external-display performance.

The host suite checks all 2,764,800 source pixels. The simulated receiver tests socket ordering, delayed and missing releases, incorrect buffer dimensions, incomplete layer creation, disconnects, resize, invalid frames, incomplete stats and a callback following timeout. It does not emulate Android's graphics driver.

## Display enrollment and trials

A cold start with no preference uses the compatible WM unless the selected
output is a wired display whose exact profile has been validated locally.
The profile digest includes the device, API level, display key, physical mode
and refresh rate. Enrollment uses a private `config/verified-<digest>` file
containing `layers`. The shipped list is empty. The user adds the display of
the running desktop with Settings → Desktop & Windows → "Use the new desktop
automatically on this display". The box is available only while independent
layers are acknowledged (`_XDESX_LIVE_STATE` 2) outside the GPU trial, and it
can always be cleared. The phone recovery command
and an explicit compatible choice set `config/xdesx-wm-compat`. Changing
outputs while running never switches the session's WM.

Each beta accepts a one-start test configuration through the shell-only frame
probe, under its own method name (`wm-beta27` here). Save work and exit the desktop normally before testing.
This does not change the persistent preference. Check the returned
`accepted=true` before opening the desktop. Use `cancel` to remove an unused
request. The existing developer WM marker takes priority.

```sh
adb shell content call --uri content://io.github.n2ray.xdesx.androidframe --method wm-beta27 --arg layers,damage,async,trace
```

Compare `compat`, `layers`, `layers,damage`, `layers,async`, `layers,direct` and
the combination. Damage clips the content copy using per-slot history.
Async forwards a validated sync file to the consumer. Direct is limited to
eligible rectangular Android or Mac proxy clients on API 36+ after the first
acknowledged X image. Maximize or tile them and check the direct submission
counter. The ordinary proxy path remains available. Check actual layer
status, routing and the output image before crediting a result.

`layers,gpu` composes the desktop into one output layer. With `trace`, each
GPU frame logs its stages as `live gpu:`.

Add `trace` to a short diagnostic run only. Capture xdesx-session.log before
the next cold start and the corresponding XDesX logcat lines, then run
`python3 tools/xdesx/summarize-live.py SESSION_LOG LOGCAT`. Compare identical
loads with tracing off for power and CPU. Sampled damage areas are logical
pixels. Missing presentation timestamps and fallback runs must be reported
separately. No app content or window titles are needed for the counters.
