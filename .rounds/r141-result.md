# Round 141 — every name that crosses a boundary after the xdesk/xdesx rename

Branch `stream/nameaudit` (based on `feat/hwvideo`). 16 commits, one per boundary. Nothing pushed; no
Burrow change; no phone, adb or ssh used.

## How the sweep was done

Not by grepping one spelling. Three inventories were built from the tree and then matched side by side:

1. **Every `XDESK_*` / `XDESX_*` token** with file:line (92 names, 514 sites) — classified by whether the
   site *exports* (shell `export`/assignment, `cmd.add("NAME=")`, `env.put`, `-E`), *reads*
   (`getenv`, `g_getenv`, `System.getenv`, `os.environ`, `$NAME`, `${NAME:-…}`), or is neither (include
   guards, enums, doc prose).
2. **Every path token** containing xdesk/xdesx (646 distinct) — then the producer/consumer of each was
   looked up (`writeAsset`, `getAssets().open`, `containerCmd`, package files, guest scripts, checks).
3. **The r122 diff** (`7328953d`, 274 files) reduced to `(old token → new token)` pairs, and for each pair
   the number of sites of *both* spellings still in HEAD — which is exactly the set of places where a
   rename landed on one side of a boundary and not the other. Everything below with "BOTH spellings" came
   from that list; reading the pair list is what found the log tags, the wake-lock tag, the log file, the
   package name, the docs' command name and the dmg link.

Then the prebuilt artifacts were read as artifacts: the pinned Mesa tarball was downloaded, its sha256
checked against `xdesk-gpu`'s pin, and `strings` run on every `.so` (section 3), the release asset names
the docs and the app point at were resolved over HTTP (section 4), and the branch/ref the docs and the
install line name were resolved against the remote (`git ls-remote`, GitHub API).

## 1. MISMATCHES FOUND AND FIXED

### 1.1 Termux CLI → app: the STOPPED broadcast — `0c5e1028`

| side | name | file:line |
|---|---|---|
| producing (CLI) | `io.github.n2ray.xdesk.STOPPED`, `-p io.github.n2ray.xdesk.x11` | `xdesk/xdesk:2472`, `xdesk/xdesk:35` |
| consuming (app) | `ACTION_STOPPED = "io.github.n2ray.xdesx.STOPPED"`; applicationId `io.github.n2ray.xdesx` | `lorie-app/.../DesktopSession.java:36`, `lorie-app/build.gradle:34` |

**MISMATCH** → both tokens fixed in the CLI (the app's package and action are the app surface). The
broadcast reached no receiver, so a `xdesk stop` never told the app its desktop had ended.

### 1.2 App → `xdesk/install.sh`: the install line — `91a84de9`

| side | name | file:line |
|---|---|---|
| producing (app) | `raw.githubusercontent.com/n2ray/xdesx/xdesx/xdesk/install.sh`, `XDESX_VERSION=<v>` | `lorie-app/.../TermuxCommand.java:33,46` (before) |
| consuming (installer) | ref must exist; `case "${XDESK_VERSION:-}"` | `xdesk/install.sh:13,88-91` |

**MISMATCH** → fixed to `n2ray/xdesx/main/xdesk/install.sh` + `XDESK_VERSION` (what MANUAL.md:100,105
already says). Checked over HTTP: `…/xdesx/xdesk/install.sh` **404**, `…/main/xdesk/install.sh` **200**
(the two accepted spellings of the ref — `xdesk/xdesk` and `xdesx/main` — both serve the same file).

### 1.3 App → CLI: the session file the editor opens — `48809a8d`

| side | name | file:line |
|---|---|---|
| producing (app) | `$HOME/.config/xdesx/sessions/NAME.sh` | `TermuxCommand.java:89` (before) |
| consuming (CLI) | `CONF=$HOME/.config/xdesk`, `SESSIONS=$CONF/sessions` | `xdesk/xdesk:50,51` |

**MISMATCH** → app writes the guest's path. Every edit made a second, empty config tree the command never
reads.

### 1.4 App → guest process table: the RUN_COMMAND shell's name — `baa0dd88`

| side | name | file:line |
|---|---|---|
| producing (app) | `argv[2] = "xdesx"` for `bash -c`, while the script run is `…/usr/bin/xdesk` | `DesktopSession.java:198-199` (before) |
| consuming | process table / `$0` of the Termux side | — |

**MISMATCH** (no reader today; r124's "the guest's session name in a process table" is `xdesk`) → fixed.
The command dialled by path is named what it is.

### 1.5 Checks → app log tags — `77753d91` (screen share), `204dfcf3` (shell server)

| side | name | file:line |
|---|---|---|
| producing (app) | `TAG = "XdesxScreenShare"` / `"XdesxShareAudio"` / `"XdesxShare"` | `screenshare/ScreenShareSession.java:41`, `screenshare/MacLan.java:36`, `MacLogin.java:41`, `screenshare/AudioReceiver.java:37`, `ShareHub.java:25` |
| consuming (check) | `logcat -s XDeskScreenShare:I XDeskShareAudio:I XDeskShare:I` | `linux/check/macshare-check.sh:81` (before) |
| producing (app) | `TAG = "XdesxShell"`, lines `"start: …"` | `ShellActivation.java:56,154-157`, `ShellServer.java:41`, `PairingService.java:29` |
| consuming (check) | `logcat -d -t 400 -s XDeskShell` | `linux/check/lifecycle-check.sh:491,496` (before) |

**MISMATCH** → checks follow the app. macshare-check's captured log was empty for every run (it printed
"was the Mac opened?"), so items a–h of a Mac share measured nothing; lifecycle-check's item h could never
see the start decision it exists to read.

### 1.6 Checks → app wake-lock tag — `423320ab`

| side | name | file:line |
|---|---|---|
| producing (app) | `newWakeLock(…, "xdesx:session")`, `("xdesx:work")` | `DesktopService.java:61`, `XdesxWake.java:23` |
| consuming (check) | `dumpsys power … grep "xdesk:"` | `linux/check/lifecycle-check.sh:303,305` (before) |

**MISMATCH** → check greps `xdesx:`. Item c ("no wake lock is held with the screen off") passed
unconditionally before.

### 1.7 Checks → app log file — `bc562215`

| side | name | file:line |
|---|---|---|
| producing (app) | `files/logs/xdesx.log` | `BuiltinLinux.java:2090`, and its own tail list `:2098` |
| consuming (check) | `/sdcard/Android/data/$pkg/files/logs/xdesk.log` | `linux/check/install-check.sh:72` (before) |

**MISMATCH** → check reads `xdesx.log`. Items 3/4/5 of install-check (resume, refusal reason,
xdesk-update's line) read an empty file.

### 1.8 Probes → app package / provider authority — `4675fd32`

| side | name | file:line |
|---|---|---|
| producing (app) | applicationId `io.github.n2ray.xdesx`; authority `${applicationId}.androidframe` | `lorie-app/build.gradle:34`, `lorie-app/src/main/AndroidManifest.xml:62-63` |
| consuming (probes) | `io.github.n2ray.xdesk.x11`, `io.github.n2ray.xdesk.x11.androidframe` | `tools/android-window/ChromeFrames.java:33`, `TwoDisplays.java:28`, `start-two.py:12`, `tools/xdesx/measure.py:66`, `tools/glx-present/display.c:189`, `AndroidManifest.xml:1`, `README.md:31,39,40` |

**MISMATCH** → probes follow the app. As a feature-split manifest the glx-present APK could not even be
installed into the base package (`split` must share the base package name).

### 1.9 Docs/UI → the CLI command name — `462a3482`

| side | name | file:line |
|---|---|---|
| producing (what exists) | `$PREFIX/bin/xdesk`; help says `xdesk setup|list|start|…` | `xdesk/install.sh:117`, `xdesk/xdesk:16-30` |
| consuming (docs/UI telling a user to type it) | `xdesx x|run|setup|list|use|start|switch|add|rm|status|stop|envs|apps|launch|keyboard|ime`, `xdesx enable-app-start`, "the xdesx command" | `MANUAL.md:124-140,165,343`, `MANUAL.zh-CN.md:144-160,185`, `DEVICES.md:20,100,212`, `MANUAL.zh-CN.md:115`, `values/strings.xml:123`, `values-zh-rCN/strings.xml:115`, `values-b+zh+Hant/strings.xml:115`, `TermuxCommand.java:90` |

**MISMATCH** → the typed name is `xdesk`. This was the whole command block of the manual — the one place
a new user copies from.

### 1.10 Docs → the Mac app's release asset — `8d66f437`

| side | name | file:line |
|---|---|---|
| producing (release) | `XDesk-macos-arm64.dmg` in `n2ray/xdesk` (v0.8.3 …) | GitHub releases, 200 |
| consuming (docs) | `n2ray/xdesx/…/xdesx-macos-arm64.dmg` | `MANUAL.md:248`, `MANUAL.zh-CN.md:260`, `docs/index.html:753` |

**MISMATCH** → 404 for all three (checked); no `dmg` exists in any `n2ray/xdesx` release. Fixed to the
published asset (the Mac side keeps its name).

### 1.11 Docs → the app's X server name — `2405c211`

| side | name | file:line |
|---|---|---|
| producing (app) | `X_SERVER = "xdesx-x11"`, started `--nice-name=xdesx-x11` | `XdesxRuntime.java:30`, `assets/xdesx/session.sh:29`, used by `BuiltinLinux.java:1998` |
| consuming (doc) | `xdesk-x11` | `docs/LIFECYCLE.md:50-51` |

**MISMATCH** → doc quotes the code's own argument; `xdesk-x11` is the Termux CLI's X on `:9`, a different
server.

### 1.12 Docs → the web display's file names — `0cd06cd8`

| side | name | file:line |
|---|---|---|
| producing (app) | `/xdesx.js`, `/xdesx.css` from `assets/web/xdesx.*` | `WebServer.java:392-393` |
| consuming (protocol doc) | `/xdesk.js`, `/xdesk.css` | `receiver/PROTOCOL.md:130` |

**MISMATCH** → doc follows the server.

### 1.13 Docs → the Ubuntu account name — `3a6d99d1`

| side | name | file:line |
|---|---|---|
| producing (package) | user `xdesk` (1000), home `/home/xdesk` | `linux/packages/xdesk-core/DEBIAN/postinst:60-75`; `BuiltinLinux.java:1178` binds `/home/xdesk` |
| consuming (doc) | "regular desktop account (normally `xdesx`)" | `docs/steam.md:5,9` |

**MISMATCH** → `xdesk`. Same family as the panel's ssh hint (eeec1517).

### 1.14 Docs → the repo's default branch — `511464b1`

| side | name | file:line |
|---|---|---|
| producing (repo) | `main` (GitHub API `default_branch`), no branch `xdesx` | `git ls-remote origin` |
| consuming (doc) | "The default branch is `xdesx`" | `MANUAL.md:368`, `MANUAL.zh-CN.md:380` |

**MISMATCH** → `main`.

### 1.15 Mac build → desktop/: the version variable — `9a8297f4`

| side | name | file:line |
|---|---|---|
| producing (workflow) | `XDESX_VERSION: 0.0.0-check` | `.github/workflows/mac-check.yml:33` (before) |
| consuming (Mac app) | `option_env!("XDESK_VERSION")`, and `build-app.sh` exports `XDESK_VERSION` | `desktop/src/update.rs:14`, `desktop/packaging/build-app.sh:12` |

**MISMATCH** → workflow follows the code. A checked build compiled in `dev` instead of `0.0.0-check`, so
the "newer version" logic took the beta branch.

## 2. PREBUILT ARTIFACT: NOT CHANGED, NEEDS A REBUILD

| artifact | reads | producer of that name | what it needs |
|---|---|---|---|
| `lorie-app/src/main/assets/linux/xdesx-accessible-caret` (ELF, aarch64, in this tree) | `XDESX_CARET_TRACE` | `tools/xdesx/accessible-caret.c:129` reads `XDESK_CARET_TRACE`; `tools/xdesx/test-chrome-caret.sh:4` exports `XDESK_CARET_TRACE` | **rebuild**. The release workflow already does it (`release.yml:41`, guest-caret job, into `assets/linux`), so released APKs are right; a build from this tree ships a caret helper that cannot be traced. `objects` also carry `_XDESX_ACCESSIBLE_INSERTION_RECT`, which matches `panel.c:669` and must stay. |

Everything else that is prebuilt is consistent (section 3.6).

## 3. BOUNDARIES CHECKED — MATCH

### 3.1 Environment variables (producer → consumer)

| name | producing side | consuming side | verdict |
|---|---|---|---|
| `XDESK_AHB_WSI` | `assets/linux/xdesx-gpu-env:51` (vendor branch), forwarded by `xdesk-sshd:63` | `linux/vendor-wsi/window-system-integration.patch:100,110,118,175,189,215` (`getenv`) | MATCH |
| `XDESK_KOPPER` | `assets/linux/xdesk-session:163` | `mesa-patches/xdesk-kopper.patch:140`; **in the published tarball** (`libGLX_mesa.so.0.0.0`, `libEGL_mesa.so.0.0.0`) | MATCH |
| `XDESK_GPU_DIR` | `assets/linux/xdesx-gpu-env:10` | `xdesx-wine-vulkan:8,11,14,18`, `xdesx-gpu-run:22`, `xdesx-probe-vulkan:4-5`, `linux/check/{steam,display}-check.sh`, probes | MATCH |
| `XDESK_VENDOR_VULKAN` | `BuiltinLinux.java:1270` (container env) | `xdesk-session:155`, `xdesk-sshd:59`, `xdesx-gpu-run:24`, `xdesx_deps.py:147` | MATCH |
| `XDESK_GPU` | `BuiltinLinux.java:1280` | `xdesk-session:123,181`, `xdesk-bench:9,17` | MATCH |
| `XDESK_MENU` | `XdesxRuntime.java:352,406` | `assets/xdesx/panel.c:81`, `client.c:266` | MATCH |
| `XDESK_BURROW_IPC` | `assets/xdesx/session.sh:26` (`$PWD/../linux/rootfs/tmp/.burrow-ipc`, i.e. `files/linux/rootfs/…`) | `lorie/src/main/cpp/lorie/shm/shmem.c:438` | MATCH (path agrees with Burrow's `src/main.c:236`, `<rootfs>/tmp/.burrow-ipc`) |
| `XDESK_LOCAL_HOSTS` | `assets/xdesx/session.sh:53` | `tools/xdesx/xfwm/hostname-rule.c:28` + `local-hostname.patch:36` | MATCH (value is `/etc/hostname`, `xdesx`, written at `BuiltinLinux.java:1537`) |
| `XDESK_AUDIO_SOCKET` / `XDESK_CLI` | `xdesk/xdesk:435` | `CmdEntryPoint.java:254`, `XWindows.java:57` | MATCH |
| `XDESK_NONCE` | `DesktopSession.java:104` | `xdesk/xdesk:67` | MATCH |
| `XDESK_SSH_PORT/MANAGED_SSH/SSH_LAN` | `BuiltinLinux.java:1893-1894` | `xdesk-sshd:8,17,19` | MATCH (name; the script's fallback port is 8222, the app always passes one) |
| `XDESK_PHONE_STORAGE`, `XDESK_REMOVABLE_STORAGE` | `BuiltinLinux.java:1273-1274` | `xdesk-session:251,269` | MATCH |
| `XDESK_LANG/ZONE/SET_LANG` | `BuiltinLinux.java:1149` | `assets/linux/xdesx-region:5,6,15,61` | MATCH |
| `XDESK_PROXY_PAC` | `BuiltinLinux.java:1617` → `/etc/xdesk/proxy.env` | `xdesk-session:13`, `network-check.sh:159` | MATCH |
| `XDESK_APP_SESSION`, `XDESK_DESKTOP_APP` | `assets/linux/xdesk-launch:90-91` | `xdesx-size-launch:97,111,123,132,208` | MATCH |
| `XDESK_VA_AHB`, `XDESK_VA_AHB_NV12`, `XDESK_ZINK_PARTIAL_BLIT_FLUSH`, `XDESK_GPU_DIAGNOSTICS`, `XDESK_AHB_DEBUG` | tests / `mpv-import-*.sh` / vendor-wsi | `mesa-patches/va-bridge-ahb-{rgb,nv12}.patch`, `zink-window-blits.patch:195`; **all five present in the tarball** | MATCH |
| `XDESK_WINE_PLACED` | `assets/linux/xdesx-wine-vulkan:23` | `vendor-wsi/placed/qualcomm.patch:48` | MATCH |
| `XDESK_KOPPER`/`XDESK_AHB_*` include guards (`XDESK_AHB_H`, `XDESK_KOPPER_H`, `XDESK_COMPUTE_FIX_H`, `XDESK_AHB_PATH_MAX`, `XDESK_AHB_ASK_*`) | — | — | not env vars (guards/enums); no boundary |
| `XDESX_KEYSTORE`, `XDESX_KEYSTORE_PASSWORD`, `XDESX_KEY_ALIAS` | `release.yml:314,355,356` (from secrets `XDESK_KEYSTORE_B64`, `XDESK_KEYSTORE_PASSWORD`, `XDESK_KEY_ALIAS`) | `lorie-app/build.gradle:65-71`, `receiver/build.gradle:18-24` | MATCH (build variables keep XDESX per r124; the secret names are GitHub's, mapped in the workflow) |
| `XDESX_PACKAGE_CACHE`, `XDESX_ANDROID_LIBRARIES` | `tools/xdesx/package-runtime.py:17`, `lorie-app/build.gradle:119` | same file / `stage-runtime-debs.py:16` | MATCH |
| `XDESK_SHARED_X` | nobody (the app says it is gone: `BuiltinLinux.java:896`) | `assets/linux/xdesk-launch:43,59`, `packages/xdesk-core/usr/bin/google-chrome-stable:14` | MATCH by absence — both readers treat unset as false; dead branch, noted in §6 |
| `XDESK_CLI_ONLY`, `XDESK_VERSION`, `XDESK_CLI_VERSION` | app (`TermuxCommand`), `xdesk/xdesk:2532`, `install.sh` | `install.sh:11,13`, `xdesk/xdesk`) | MATCH after 1.2 |

### 3.2 Paths, sockets, directories

| name | created by | opened by | verdict |
|---|---|---|---|
| `/usr/local/lib/xdesk-gpu` | `BuiltinLinux.java:1435`, Burrow `-k` at `:1194` | `xdesx-gpu-env:6` | MATCH (r139 fix holds) |
| `/usr/local/bin/xdesx-gpu.id` | `BuiltinLinux.java:1449` (`writeAsset`) | `xdesx-gpu-env:7` | MATCH |
| `/usr/local/bin/xdesk-session`, `xdesk-launch`, `xdesk-asuser`, `xdesk-sshd`, `xdesk-update`, `xdesk-repair`, `xdesk-camera`, `xdesk-audiod` | `writeAsset` (925-968, 1339, 1416, 1892) | callers at `BuiltinLinux.java:1180,1200,1350,1417,1893`, `xdesk-session:57,61,217,293,294,296` | MATCH |
| `/usr/local/bin/xdesx-gpu-env`, `xdesx-gpu-run`, `xdesx-run`, `xdesx-size-launch`, `xdesx-region`, `xdesx-probe-vulkan`, `xdesx-wine-vulkan`, `xdesx-immodules.cache`, `xdesx-accessible-caret`, `xdesx-sdl2*.so`, `xdesx-profiles`, `xdesx_deps.py` | `writeAsset` (871-967, 1147, 1447-1448) / CI `release.yml:41-54` | `xdesk-session:156,221-222,298`, `xdesk-launch:71,74,76,78,81,88`, `xdesk-sshd:60`, `BuiltinLinux.java:827,1148`, `input-check.sh:137` | MATCH |
| `/usr/lib/xdesk/xdesk-gpu`, `/usr/lib/xdesk/sudo`, `/usr/lib/xdesk/setpriv-root` | package tree | `xdesk-update:50,54`, `display-check.sh:94`, `update-alternatives` | MATCH |
| `/etc/apt/preferences.d/xdesk-mesa`, `/etc/apt/sources.list.d/xdesk.sources`, `/usr/share/keyrings/xdesk-archive.asc` | `xdesk-gpu:31,42`; `xdesk-update:30-46` | `display-check.sh:181`, `install-check.sh:140`, apt | MATCH |
| `/etc/xdesk/proxy.env`, `/etc/xdesk/ssh/{sshd_config,authorized_keys}` | `BuiltinLinux.java:1621,1845-1856` | `xdesk-session:13`, `xdesk-sshd:25,27,32` | MATCH |
| `/var/lib/xdesk/gpu` | `xdesk-gpu:28,94` | `display-check.sh:174`, `install-check.sh:140` | MATCH |
| `/var/lib/xdesk/installing` | `BuiltinLinux.java:65` (written and deleted) | nobody | one-sided marker (§6) |
| `/mnt/xdesx`, `~/xdesx` | `BuiltinLinux.java:1244-1247`, `XdesxFiles` | `xdesk-session:246-249`, `storage-check.sh:148-151`, `devices-check.sh:108` | MATCH |
| `/mnt/phone`, `/mnt/usb` | `PhoneStorage.java:37,42` | `xdesk-session:251-281` | MATCH |
| `/tmp/xdesk-audio.sock`, `/tmp/xdesk-mic.sock`, `/tmp/xdesk-camera.sock` | `linux/audio/xdesk-audiod.c:42,…`, `linux/camera/xdesk-camera.c:59` | `XdesxLinux.java:473`, `LinuxMic.java:28`, `LinuxCamera.java:69` | MATCH |
| `/tmp/runtime-xdesk` | `xdesk-session:18` | `packages/xdesk-core/etc/profile.d/xdesk-pulse.sh:1` (`PULSE_SERVER`) | MATCH |
| `/tmp/.xdesk-ahb-<uid>-<display>` | `zink-ahb-session-socket.patch:232` (server side) | same function (client side); **in the tarball** as `/tmp/.xdesk-ahb-%u-%s` | MATCH (one file, both ends) |
| `/usr/local/share/xdesx/legacy-profiles` | `BuiltinLinux.java:931-938` | `xdesx-run:51` | MATCH |
| `/usr/local/share/fonts/xdesx`, `/etc/fonts/conf.d/55-xdesx-phone-font.conf` | `UiFont.java:44`, `xdesk-session:117-118` | fontconfig (directory scan) | MATCH |
| `/etc/vulkan/implicit_layer.d/xdesx-vendor-wsi.json` → `$XDESK_GPU_DIR/xdesx-vendor-wsi.json` | `xdesx-gpu-env:46` | Vulkan loader; the file is produced as `xdesx-vendor-wsi.json` at `build-runtime.sh:57,60` | MATCH |
| `/etc/ld.so.conf.d/xdesx-gpu.conf` | `xdesx-gpu-env:41` | ldconfig | MATCH |
| `/etc/chromium.d/xdesk` | `xdesk-session:166-186` | Debian Chromium (directory scan) | MATCH |
| `/tmp/termux-va/termux-va.sock` | `BuiltinLinux.java:806-810` | Mesa's termuxva driver default | MATCH (name unchanged by the rename) |
| `~/.config/xdesk/*` (sessions, envs, keymap), `$PREFIX/tmp/xdesk/*` | CLI | CLI, app's editor (fixed in 1.3) | MATCH after 1.3 |
| `$XDG_CONFIG_HOME/xdesx/profiles`, `~/.local/state/xdesx/app-sizes` | `xdesx-run:187`, `xdesx-size-launch:196` | same tools | MATCH (app-side tool data) |
| abstract sockets | none named xdesk/xdesx (grep) | — | n/a |

### 3.3 Android names

| name | producing side | consuming side | verdict |
|---|---|---|---|
| action `io.github.n2ray.xdesx.BUILTIN_LINUX` | app `DEBUG_ACTION`, `BuiltinLinux.java:144` | `install-check.sh:22`, `lifecycle-check.sh` `$action`, `docs/LIFECYCLE.md:156-163`, `start-two.py:57` | MATCH (e4448b6e) |
| action `io.github.n2ray.xdesx.STOPPED` + extra `nonce` | app `DesktopSession.java:36` | CLI (fixed 1.1) | MATCH after 1.1 |
| package `io.github.n2ray.xdesx` | `lorie-app/build.gradle:34` | checks (`host.sh:41`, `install-check.sh:21`, `lifecycle-check.sh:44`, `macshare-check.sh:215`), probes (fixed 1.8), CLI (fixed 1.1), `storage-check.sh:204` | MATCH |
| authority `${applicationId}.files` | `AndroidManifest.xml:57-58` | `storage-check.sh:204` | MATCH |
| authority `${applicationId}.androidframe` | `AndroidManifest.xml:62-63` | probes (fixed 1.8) | MATCH after 1.8 |
| receiver `io.github.n2ray.xdesk.receiver` | `receiver/build.gradle:5,8` | its own manifest/classes, `docs` | MATCH (receiver keeps its name) |
| log tags `Xdesx*`, `xdesx`, `BuiltinLinux`, `LorieNative` | app classes, `lorie/.../InitOutput.c:81` | checks (fixed 1.5), `docs/LIFECYCLE.md:156` note | MATCH after 1.5 |
| wake-lock tags `xdesx:session`, `xdesx:work` | `DesktopService.java:61`, `XdesxWake.java:23` | `lifecycle-check.sh:303` (fixed 1.6) | MATCH after 1.6 |
| process names `xdesx-x11`, `xdesx_shell` | `XdesxRuntime.java:30`, `ShellServer.java:39` | `lifecycle-check.sh:105,179,365,471-485`, `frame-clock.sh:66`, `chrome-drop.sh:68`, `measure.py:65` | MATCH |
| notification channels `builtin_linux`, `desktop`, `install`, `xdesk_pairing` | each service creates and posts its own | — | no boundary (id is internal and persisted; not renamed here, §6) |
| intent extras `io.github.n2ray.xdesx.sender_uid`, `xdesk_command_id`, `com.termux.RUN_COMMAND_*` | app sets/reads both ends | — | MATCH |
| log file `files/logs/xdesx.log` | `BuiltinLinux.java:2090` | `install-check.sh:72` (fixed 1.7), `docs/LIFECYCLE.md:55,61,136` | MATCH after 1.7 |
| web display `/xdesx.js`, `/xdesx.css`, `/ws`, port 47150 | `WebServer.java:59,392-393` | browsers; `receiver/PROTOCOL.md:130` (fixed 1.12) | MATCH after 1.12 |

### 3.4 Users, hosts, mDNS, package names in UI/docs

| name | producing side | consuming side | verdict |
|---|---|---|---|
| Ubuntu user `xdesk` (1000), `/home/xdesk` | `packages/xdesk-core/DEBIAN/postinst:60-75`, `BuiltinLinux.java:1175-1178` | `xdesk-session:17,215-217`, `xdesk-sshd:57`, `host.sh:242`, panel hint (`assets/xdesx/panel-linux.h:390,396`), `docs/steam.md:5,9` (fixed 1.13) | MATCH after 1.13 |
| guest hostname `xdesx` | `BuiltinLinux.java:1537` (overrides the image's `xdesk`, `build-rootfs.sh:68`) | `session.sh:50-53` → `XDESK_LOCAL_HOSTS`; `MANUAL.md:219`, `hwvideo/README.md:406` | MATCH (app rewrites at every start; docs agree) |
| mDNS `_xdesk-display._tcp` | `WirelessDisplay.java:69` | `receiver/.../MainActivity.java:53`, `receiver/README.md:18`, `PROTOCOL.md:10` | MATCH |
| apt package `xdesk-core` | `packages/xdesk-core/DEBIAN/control`, `xdesk-update:8,66-84` | `check-need.sh`, `install-check.sh:135-137`, `display-check.sh:94` | MATCH |
| apt repo `https://n2ray.github.io/xdesk-apt`, suite `resolute` | `build-debs.sh:12-13`, `make-repo.sh` | `xdesk-update:32,45` | MATCH |
| image `xdesx-ubuntu-apps-arm64.tar.gz` in release `xdesx-ubuntu-apps-r2` | `linux-rootfs.yml:56,83` | `BuiltinLinux.java:50,66` | MATCH (the release exists) |
| download URLs in docs | — | `MANUAL.md:100,105`, `docs/steam.md:22`, `README.md:5`, `MANUAL.md:248` (fixed 1.10) | MATCH after 1.10; `README*:5` (`…/releases/latest/download/xdesx.apk`) is 404 **today** only because `releases/latest` is a `runtime-debs` release (§6) |
| default branch `main` | repo | `MANUAL.md:368`, `MANUAL.zh-CN.md:380` (fixed 1.14) | MATCH after 1.14 |
| profile catalogue `…/n2ray/xdesx/main/profiles/` | `profiles/` in the repo | `xdesx-run:678` | MATCH (200) |
| Sarasa font release `xdesx-font-sarasa-ui-sc-1.0.44` | release assets `SarasaUiSC-{Regular,Bold}.ttf.gz` | `UiFont.java:32,35-36,85` | MATCH (200; sha256 + size pinned in code) |

### 3.5 Burrow (pinned source read, `/Volumes/T2/Projects/burrow`)

| name | producing side | consuming side | verdict |
|---|---|---|---|
| `-k /usr/local/lib/xdesk-gpu` | `BuiltinLinux.java:1194` | Burrow's `-k` binding; `xdesx-gpu-env:6` | MATCH (1397124a) |
| `-B <home>:/home/xdesk`, `-b /mnt/xdesk` free | `BuiltinLinux.java:1178,1245` | Burrow `-B` guest-path symlinks | MATCH |
| `<rootfs>/tmp/.burrow-ipc`, `r<id>` removed segments | Burrow `src/main.c:236`, `src/path.c:946`, `src/sysv.c` | `shmem.c:438` (`XDESK_BURROW_IPC`) | MATCH |
| `/home/xdesk/.local/share/Steam/steamrtarm64/` | Burrow `src/steam-owner.c:6` | guest Steam layout (`docs/steam.md:70-80`) | MATCH |
| no `XDESK_*` env in Burrow | — | — | consistent: Burrow takes names as argv only |

### 3.6 Prebuilt artifacts pinned by URL+sha

| artifact | checked | verdict |
|---|---|---|
| Mesa `…xdesk23_ubuntu_resolute_arm64.tar.gz` (pinned in `packages/xdesk-core/usr/lib/xdesk/xdesk-gpu:23-25`) | downloaded: sha256 `72d7a3d3…c890` **= the pin**. `strings` on all 4 ELFs: reads `XDESK_KOPPER` (GLX/EGL), `XDESK_AHB_DEBUG`, `XDESK_GPU_DIAGNOSTICS`, `XDESK_VA_AHB`, `XDESK_VA_AHB_NV12`, `XDESK_ZINK_PARTIAL_BLIT_FLUSH`, `HYBRIS_LINKER_DIR`, and the path `/tmp/.xdesk-ahb-%u-%s`. **No `XDESK_AHB_WSI`, no `XDESX_*` at all** | MATCH — every name it reads is one this tree exports (and the r140 gate change is in the published bytes: the gate is `HYBRIS_LINKER_DIR`, not a spelling) |
| runtime-debs release `runtime-debs-2026-12-11-22d16d52` | `tools/xdesx/packages.lock.json:2`; the release exists with those asset names | MATCH |
| Burrow `libburrow.so` (pinned `jniLibs/burrow.lock`) | names taken as argv; no env in Burrow's source | MATCH |
| `xdesx-accessible-caret` (in-tree binary) | §2 | **MISMATCH — needs a rebuild** |

## 4. What needs the phone (exact commands)

Nothing in this round can be finished on a phone-less machine. After Claude builds a beta with these
commits, in the desktop terminal:

```sh
# 1) log tags + log file + wake lock (1.5, 1.6, 1.7): a share with a Mac, then
bash linux/check/macshare-check.sh          # must capture a non-empty log now
bash linux/check/lifecycle-check.sh         # items c and h must now see the app's lines
bash linux/check/install-check.sh --update  # item 3/4/5 read xdesx.log

# 2) install line (1.2): with Termux on the phone,
#    Settings › Termux, tap Install: the copied line must be
#    curl -fsSL https://raw.githubusercontent.com/n2ray/xdesx/main/xdesk/install.sh | XDESK_VERSION=v<app> bash
#    and must fetch the app's own release.

# 3) CLI → app (1.1): in Termux,  xdesk stop  with a Termux desktop running;
#    `adb -s 100.87.29.44:5555 logcat -d | grep -i stopped` must show the app noticing it.

# 4) editor (1.3): Settings › Devices › Linux › Linux desktops must open
#    ~/.config/xdesk/sessions/<name>.sh (not xdesx/sessions).

# 5) process name (1.4): start a desktop from Termux, `ps -ef | grep xdesk` in Termux:
#    the bash -c wrapper is named `xdesk`, not `xdesx`.
```

Not testable at all without network: nothing here.

## 5. What was verified here, and how

* Every claim about an existing name is a `file:line` in this document; every "does not exist" is an
  HTTP/API/git answer: install ref 404 vs 200, Mac dmg 404 in `xdesx` and 200 in `xdesk`, `default_branch`
  `main`, no branch `xdesx` in `origin`, font assets 200, profile catalogue 200.
* The Mesa pin and artifact contents: sha256 and `strings` (section 3.6).
* `bash -n` on `xdesk/xdesk` and the three edited check scripts; `xmllint` on the three `strings.xml`;
  `sh -n` on `xdesk-session`, `xdesk-launch`, `assets/xdesx/session.sh`.
* `sh lorie-app/src/test/lifecycle/run.sh` → `DesktopStateCheck: 415 checks ok`,
  `SessionProcessesCheck: 29 checks ok` (unaffected, but it is the JVM gate for the desktop's process
  names and it still passes).
* No Java compile of the Android app (needs the SDK; changes are string literals only).

## 6. Open questions / notes (no code change)

1. **`xdesk/xdesk` update path vs the app's releases.** `install.sh:9` sets `REPO=n2ray/xdesk` and
   downloads `xdesk.apk` from there (v0.8.3), while this app publishes `xdesx.apk` to `n2ray/xdesx`
   (v0.3.7). The install line now resolves (1.2), but *what it installs* is still the other product's
   APK. Not a rename mismatch — a product question for the owner: should `install.sh` (or a copy under
   `xdesx/main`) fetch `xdesx.apk` from `xdesx`, or does the xdesx app never install the Termux CLI?
2. **`releases/latest` on `n2ray/xdesx` is a `runtime-debs` release**, so every
   `…/releases/latest/download/xdesx.apk` link (README.md:5, README.zh-CN.md:5) is 404 today. The
   runtime-debs releases should be published as pre-releases (`gh release create --prerelease`), or the
   links should name `vX.Y.Z`. Release hygiene, not a name.
3. **`/var/lib/xdesk/installing`** is written and deleted by `BuiltinLinux.java:1342,1381,1427`; no guest
   script reads it (`xdesk-update` uses `/tmp/xdesk-updating`). One-sided.
4. **`XDESK_SHARED_X`** is read by `xdesk-launch:43,59` and `packages/xdesk-core/usr/bin/google-chrome-stable:14`
   but no producer exists (the app records that the shared-X distinction is gone). Dead branch, harmless.
5. **`/etc/xdesk/MANUAL.md` and `/usr/share/doc/xdesk-core/MANUAL.md`** — `storage-check.sh:153-154`
   accepts either, but neither the package nor the app installs one (build-debs.sh copies no docs). The
   check falls to its NOTE path. Not a rename; worth deleting one of the two names or shipping the file.
6. **`xdesk-sshd:8`** falls back to port 8222 while the app's `sshPort()` and `network-check.sh:9` say
   8223. The app always passes `XDESK_SSH_PORT`, so it is dead, but the two numbers disagree.
7. **Notification channel id `xdesk_pairing`** (`PairingService.java:30`) is app-side and internal (not
   user-visible, no second reader). Left alone: renaming would only drop the user's per-channel settings,
   which "no backward compatibility" permits but nothing requires.
8. Historical docs that still say `xdesk-x11`/`XDeskActivity`/`XDeskCar` as logcat tags
   (`xdesk/ext-apps/SPEC.md:154,177`, `MACMENU.md:5,47` describing the "old shell") were left as they
   are: they are design records, not instructions, and one is explicitly marked as describing a shell
   that no longer exists.
