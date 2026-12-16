# xdesx experimental window manager

The `glx` development branch adds a one-session trial of `xdesx-wm`. The current desktop remains the default. The trial uses the existing X server, panel and Ubuntu app session. Rendering still goes through the desktop's single X output. Enabling this trial will **not** make Linux windows into Android layers.

## Run the host checks

From the repository root, use a C11 compiler, Python 3, Xvfb, xauth, libX11 and the XTest development library. The Linux path uses pkg-config. The macOS path supports XQuartz under `/opt/X11`. XTest is only linked into the host test client.

```sh
sh tools/xdesx/test-wm.sh
python3 tools/xdesx/test-wm-session.py
sh lorie-app/src/test/lifecycle/run.sh
```

The first command runs the state replay, starts a private Xvfb with temporary authorization and tests actual X clients. The second runs the production session shell with substitute processes in temporary directories, including a failed handshake and a hung manager. The last runs JVM tests for desktop ownership. These checks do not require a phone.

## Opt in for one desktop start

The desktop packaging task compiles `main.c` for the same arm64 Bionic runtime as the panel. Its runtime link is `bin/xdesx-wm` → `libxdwm.so`. Use a development build containing both the binary and the updated session script.

With the desktop stopped, create an empty file named `files/xd/run/xdesx-wm-once` inside the application's private data directory. This is a developer control. An ordinary Ubuntu terminal has a different working directory. Delete the file to cancel the request before launch.

1. The desktop shell acquires its existing session lock and starts X and D-Bus. A duplicate launcher cannot consume the request.
2. The shell consumes the marker before starting the trial. The WM claims root redirection, adopts existing windows and publishes its EWMH properties before it acknowledges readiness on fd 3.
3. If startup fails, reports a malformed response or times out after about two seconds, the shell reaps the trial process before starting the usual manager. A successful start launches just one panel and one WM.
4. The next desktop start uses the default manager. There is no live replacement after the trial has acknowledged readiness. If the trial fails later, save any work you can before ending the desktop. Ending a desktop closes its windows.

## Contract and limits

| Area | Implemented | Still to validate or build |
| --- | --- | --- |
| Identity | Session, creation serial and XID identify a client. Transient parents and interactive operations refer to that key. | Per-output and buffer generations when the presentation bridge is added. |
| Window policy | One workspace, existing-window adoption, requested geometry, stacking, activation, minimize/restore, maximization and fullscreen. | Placement history, modal groups, panel-specific rules and migration across displays. |
| Interaction | First-click replay, WM_TAKE_FOCUS, WM_DELETE_WINDOW, EWMH move/resize by keyboard or pointer. Arrows adjust by 10 px before size hints. Enter accepts and Escape cancels. | Server-side frames, global shortcuts, IME integration and full Android/remote input parity. |
| Panel | Client lists, active window, allowed actions, dock struts and a single work area. | Actual packaged panel and Chrome on the target device. Xvfb uses a synthetic dock and client-side shadow extents. |
| Display | Ordinary X windows and a single screen. Override-redirect popups are left to their owners. | No compositor in the trial. Transparent popups may be black. Android per-window presentation is separate work. |

For the first device session, verify both desktop startup modes, then a terminal and a browser together. Check real menu activation, focus, fullscreen restore, the panel and teardown. Keep the trial opt-in until transparent windows and output recovery work. Use the existing [window checks](../../../linux/check/window-check.sh) for actual browser geometry and the [lifecycle checks](../../../linux/check/lifecycle-check.sh) for process ownership.

The next prototype should export a regular GTK window and a translucent popup independently while overlapped, then reallocate on resize. Retire a buffer only after the consumer releases it. The [GLX prototype](../../glx-present/README.md) provides a reference for the Android consumer. It requires a special producer and does not establish that arbitrary X pixmaps are shareable.
