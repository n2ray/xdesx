# Mac Lab on Android ARM64

This xdesx 0.3.5 experiment runs the ARM64 LC_MAIN entry point of Simon Tatham's published Puzzles.app (20230918.2d9e414). The native Bionic child loads Mach-O, registers guest Objective-C classes and translates the subset of Cocoa drawing and events used by Fifteen. It has no Ubuntu, Burrow, remote Mac or GPU translation dependency.

The guest builds its menus. The host chooses the guest's Fifteen menu item by title and dispatches its original action. The Android view presents guest rectangles, paths and text. A tap goes to the guest image view's mouseDown: and mouseUp: methods. The menu row in the client area reads File and Edit from the guest menu tree. Choosing New Game, Undo or Redo dispatches the guest item to its target or the current guest window. Tile generation, move validation, animation and history all execute inside the original binary.

## Build

On macOS, set ANDROID_HOME, ANDROID_NDK_HOME and JAVA_HOME. The standalone test package uses Android platform 35, build-tools 35.0.0, JDK 21, the NDK and an Android debug keystore. The source and release downloads are pinned by SHA-256. Install 7zz for extracting the official DMG.

From the xdesx checkout:

```sh
experiments/mac-puzzles/prepare.sh
python3 experiments/mac-puzzles/prepare-xcalc.py
./gradlew -PxdeskVersion=0.3.5-maclab.2 :lorie-app:assembleStandaloneDebug
```

Open the Mac tab of the experimental desktop launcher. Select Puzzles · Fifteen. It uses xdesx's existing Android window presenter. Run prepare.sh again after a Gradle clean. The original bundle is staged under lorie-app/build/puzzles; the host executable ships in the native library directory.

For an independently installable test APK, after prepare.sh:

```sh
export CYPORT="$PWD/build/puzzles/CyPort-Android-5fc19ef6381ac4db72797f8b06249dcf9f3b5575"
experiments/mac-puzzles/package.sh "$PWD/build/puzzles/companion" \
    "$PWD/lorie-app/build/puzzles/assets/Puzzles.app"
```

## Acceptance and scope

With the independent package, tap any tile next to the empty cell, then select Edit → Undo. On Xiaomi 15 Ultra the original 5 tile moved one cell left and the captured board after Undo matched the initial pixels. The CLI test also observed all 15 numbered tiles and the empty cell return to their starting positions through the same guest event loop. To repeat the CLI test, place libpuzzles_host.so and Puzzles.app in /data/local/tmp/xdesx-fifteen-test and run check-moves.py with the adb serial.

The published executable SHA-256 is 761fd5d6a550c256912bd935a6922df3577fe3b740c333a7b62156f6df60901c. The signed bundle is packaged intact. The activity extracts the main executable to private storage for loading. Help resources, other puzzle menus, document open/save and general-purpose AppKit are outside this prototype. The host recognizes only its bundled input and launches no user-selected executable.

Source and licenses: [Puzzles](https://www.chiark.greenend.org.uk/~sgtatham/puzzles/) (MIT, bundled Help/licence.html), [CyPort-Android](https://github.com/K1rAQu/CyPort-Android/tree/5fc19ef6381ac4db72797f8b06249dcf9f3b5575) (loader, libSystem adapters and Objective-C dispatch). The build excludes CyPort's game and graphics directories.


## XQuartz calculator

Install XQuartz 2.8.5 on the build Mac or set XQUARTZ_PREFIX to its extracted /opt/X11 directory. prepare-xcalc.py verifies the original universal xcalc 1.1.1 executable and its XCalc application defaults, then stages four checksum-pinned Termux packages (Xaw, Xt, Xmu and Xpm) and their licenses. The guest consumes the existing desktop’s X11 socket and libraries. Its 31 X toolkit imports bind to Bionic functions and widget-class data. CyPort supplies the Mach-O execution path and Darwin CRT. The additional libc bindings are index and __strlcpy_chk.

Select xcalc in the launcher's Mac tab. Click 7, *, 8 and = to display 56. Click AC to return to 0. The Mac executable owns the calculator state and the X11 window. The desktop supplies ASCII labels for three keys whose original resources request the Adobe Symbol bitmap font. The package is io.github.n2ray.xdesx.maclab.

For the AppKit path, slide a numbered tile in Fifteen, choose Edit → Undo, then Edit → Redo. xfwm4 decorates the window. The menu row and popup belong to that window’s client area and actions go over its private pipe. File → New Game and Edit → Undo/Redo are the supported menu commands. General responder chains, dynamic menu validation, shortcuts, and nested menus are outside this version.
