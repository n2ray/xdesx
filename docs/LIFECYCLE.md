# Lifecycle and install: what keeps the desktop alive, and what may end it

Two subsystems, one question each: *what may Android do to a running desktop*, and *what happens when an install is
interrupted*. This page is the map; the code it describes is `Background`, `XdesxWake`, `InstallService`,
`SystemHealth`, `XdesxRuntime` (the desktop), `BuiltinLinux` (the system), `XdesxLinux`, `LinuxService`,
`SessionProcesses`/`ProcessTable` (the accounting), and the acceptance scripts in `linux/check/`.

## Who may (re)start what

The desktop is the app's own: `XdesxActivity` starts `XdesxRuntime` (X at `:19`, the window manager, the panel), and
the guest's system is the app session `XdesxLinux` runs inside it. One app, one desktop.

| Event | What runs | Why |
|---|---|---|
| The user opens the app (launcher, notification, `am start`) | `XdesxActivity.onCreate` / `onNewIntent` → `XdesxRuntime.run()`: the desktop at `:19` | It is the app's window: nothing else draws it |
| The desktop's session or its X server dies by itself | Reported at once (`the desktop's session ended: ending the rest of it`), the rest of the desktop ended with it, **never restarted** | An X server alone is a screen with nothing on it, and a shell whose X is gone draws nothing (beta.48). Starting it again is the user's: the next open of the app |
| Android kills the app (cleaner, memory, phantom processes); then the app starts again | `onCreate` starts the desktop again; an interrupted install continues (`BuiltinLinux.resumeInstall`) | One relaunch restores the desktop (must-have 8d) |
| A Linux program is opened from the panel, or the panel asks to be warmed (`linux-warm`) | `XdesxLinux` starts the system's session (`XdesxLinux.startSession`) | The desktop is X, the window manager and the panel; the system's session is what a program needs (sound, portals, cameras) |
| The user stops it (notification) | `BuiltinLinux.stop()`: the system's session ends, the desktop stays | A stop is the session's end, not the app's |
| `am broadcast … --es cmd stop/install/reset/…` (adb) | the same calls | The acceptance scripts' way in |

Nothing else ends the desktop: with the screen off it keeps running (must-have 8c is "no wake lock of ours", not "nothing
runs"), and ending a desktop nobody is watching is a product decision that is not this app's to make.

## One system, one session

The app has two things on one Ubuntu system — its own **desktop** (X at `:19`, the window manager and the panel, all of
them the app's own programs) and the **system's session** (`XdesxLinux`: the guest's base session and the programs the
panel opens, on the desktop's X). The session starts over the rootfs, `/dev/shm`, `/home/xdesk` and the package
database; the desktop needs none of them, and it runs from the moment the app is open, whether or not anything is
installed.

So there is one **session**, and `BuiltinLinux` owns it — it owns the rootfs, the home, `/dev/shm`, the install and SSH:

- `XdesxLinux.startSession()` calls `endForAppSession()` first: what an ended session left behind (a sound server, a
  camera daemon, a browser) is ended the way a user stop would end it (SSH kept if it runs on its own), so a new session
  never starts beside the leftovers of an old one (a desktop with no microphone, beta.32);
- a stop ends the same set, and `/tmp` is cleared before the next session.

"The session's processes" is not a name list: a session is the trees of the Burrow loaders the app started for the
system — every orphan of the container ends up in one of them (a loader is a subreaper) and SIGTERM to a loader ends its
whole tree (`main.c` `kill_tree`) — plus the app's video helper, which is restarted with it (`BuiltinLinux.ours()`). A
guest program cannot be identified by its own `/proc` entry on Android: its command line is the guest's (`pipewire`,
`sh` — names the app's own shell uses too), and `/proc/<pid>/exe` of another process cannot be read (app processes are
not dumpable), so the loaders are what is asked for, by the command line the app gave them. The rules are
`SessionProcesses`, a decision over a process table (`ProcessTable` reads it from `/proc`), so a JVM check
(`lorie-app/src/test/lifecycle`) replays the tables a phone actually had.

**The desktop is its shell and its X server both.** The app's desktop is one `sh session.sh` (XdesxRuntime's) and the
`xdesx-x11` X server that shell started: `BuiltinLinux.running()` is `SessionProcesses.desktop(table, "…/xd/session.sh",
"xdesx-x11")`, and `state=RUNNING` means exactly that — an X server alone is a screen with nothing on it, black but for
the pointer, which is what beta.48 left on the phone while the app said RUNNING. `desktop=1` adds the panel below that
shell: a desktop that says it runs and draws nothing is the same black screen. `XdesxRuntime` waits for the shell to exit or for
a Binder death notification from the verified X server. It checks once a second when the server identity or
notification cannot be established. If either process exits on its own, the runtime stops the other, writes `the desktop's session ended: ending the rest of it` to
`xdesx.log`, and reports STOPPED. Nothing restarts it.

**A command is never dropped.** `stop()` takes one gate (`begin()`); a stop that arrives while an install, a stop or
the SSH server's own start holds it is kept and runs when that one ends (the last word wins). Silently dropping it is
how a user's stop ended as a running session (beta.48: five start/stop cycles in 76 s).

`stopNow()` sends SIGTERM, then SIGKILL after two seconds, and writes what is still there afterwards to `xdesx.log`. A
leftover is not cosmetic: `/tmp` (the runtime directory with the sound server's and the camera's sockets) is cleared
before the next session, so a process that outlived its session is a desktop with no microphone. `clearSystemTmp()`
clears it only when nothing of ours runs at all, so the one stop that leaves something running — SSH, see below — never
has a `/tmp` cleared under it.

The foreground service is part of that: one `LinuxService`, started when the desktop starts (and by the app session),
with the notification naming it and the microphone and camera types only while it is the app session's.
`BuiltinLinux.sessions()` counts the system's sessions (0 or 1) and is published as `sessions=` in the status line, so
`linux/check/lifecycle-check.sh` can assert "at most one" on a phone instead of inferring it from service bookkeeping.

## The two Android exemptions (`Background`)

A phone's defaults kill a desktop that nobody is looking at, in two independent ways.

1. **Doze / app standby.** A foreground service keeps the process alive, but Doze suspends the network and the app's
   jobs, which stops downloads and updates. The exemption is controlled by Android's battery optimisation settings.
   Select xdesx in the system list. On phones without that list, open Battery in the app details.
   xdesx reads whether the exemption is in force
   (`PowerManager.isIgnoringBatteryOptimizations`, published as `battery=ON|OFF` in the status line) and links to the
   system settings from **性能与电源 › 后台与电量** (settings › 性能与电源 in the panel), which says 已开启 / 未开启.
   It is the owner's setting, not the build's: the acceptance check reports it as one.
2. **Android's child-process limit** ("phantom process killer", Android 12+). Every process the app starts is a
   *phantom process* to ActivityManager (it is in the app's cgroup, but AMS never started it). When the device has more
   than `ActivityManagerConstants.MAX_PHANTOM_PROCESSES` of them — **32 by default, for all apps together** — the
   surplus is `SIGKILL`ed, least important app's first (`PhantomProcessList.trimPhantomProcessesIfNecessary`, AOSP 16).
   A desktop with a browser has 40 or more. There are two exemption paths, and which one the phone uses depends on the
   ROM:

   | Path | Where | Honoured by |
   |---|---|---|
   | `device_config put activity_manager max_phantom_processes 2147483647` | shell user only; the app asks its own shell server (`IShellServer.run`) | AOSP 12+ **and HyperOS/MIUI/ColorOS/MagicOS/OriginOS**, which ignore the setting below |
   | `settings put global settings_enable_monitor_phantom_procs 0` | app, with `WRITE_SECURE_SETTINGS` (granted by `ShellServer`); the Developer options switch writes the same key | AOSP 12L+; **not read on HyperOS** (often `null`) |

   The app applies the `device_config` path first, which leaves `settings_enable_monitor_phantom_procs` exactly as the
   ROM had it — the 1.0 bar asks for a phone with that setting untouched. The global setting is a fallback for ROMs
   where `device_config` is not reachable (no shell server: a Shizuku user whose server is down). The result is read
   back, and `Background.childProcesses()` reports `ON`/`OFF`/`UNKNOWN` from what the system actually says.

   It is deliberately **not** frozen with `device_config set_sync_disabled_for_tests persistent`, which would stop
   *every* remote-config update on the user's phone. Instead `Background.ensureExemptions` — at every app start and after
   every desktop start — reads the limit and writes only when the reported value is below what a desktop needs (any real
   session has more processes than the default 32), then logs the before and after once: a phone that is already fine
   costs one read and no write.

   Where the app cannot do it (no shell, refused), the page opens Developer options at AOSP's switch and says so. The
   user sees one screen: **devices › built-in Linux › Background & power**.

## The wake lock (`XdesxWake`)

One `PARTIAL_WAKE_LOCK` named `xdesx:work`, with named reasons: `INSTALL` (an install or reset is writing to disk),
`TRANSFER` (a download is in flight), `AUDIO` (an `AudioTrack` is actually playing), `KEEP_AWAKE` (the user's switch in
the running notification, for SSH). Nothing else holds the CPU: a desktop that merely runs does not, so with the screen
off the phone reaches `mWakefulness=Asleep` (must-have 8c), while a download or a download's install keeps it awake
instead of pausing at 40%.

`LinuxService`'s old private wake lock is now `KEEP_AWAKE` in the same place, so `dumpsys power` has one answer and
`linux/check/lifecycle-check.sh` item c can assert "no wake lock of xdesx with the screen off" without exceptions.

`AUDIO` follows `AudioPlayer`'s track — it is held while a track actually plays, which covers every sound the app plays
itself (the applications session, and the Termux desktop). A session whose sound reaches Android some other way is not
covered by it; item c prints the `wake=` value it measured, so a phone that plays sound with no `audio` in that field
is a finding, not an assumption.

## Install, update, reset

- **Under a foreground service.** `InstallService` (type `specialUse`) runs from the first byte of the download to the
  end of the core install, holds `INSTALL`, and shows a cancel action. Without it the process is frozen when the user
  looks at another app, and a 437 MB download dies at the read timeout.
- **Refused before the work starts**, each with its own words and code (`BuiltinLinux.errorCode()`):
  `space` (needs ≈ image + 4.1 GB unpacked + core, `StatFs` on the app's files), `network` (no network that can reach
  the internet and no cached image), `checksum` (pinned SHA-256), `core` (the repository has no xdesk-core as new as
  the app needs — `xdesk-update` exit 4), `unpack` (anything else).
- **A cached image is hashed once**, and the answer is written next to it (`<image>.sha256`): a reset after a damaged
  download used to unpack the damage.
- **Resumable across a kill.** The partial file (`<image>.r2.part`) survives, `install_pending` is saved, and the next
  app start continues from the byte reached (`download: resuming at N MB` in `xdesx.log`).
- **A killed update cannot leave a half-configured dpkg.** Before an install and before every start, the app writes
  `xdesk-repair` into the system and runs it as root (`dpkg --configure -a`, then `apt-get -f install` when needed); a
  marker in `/var/lib/xdesk/installing` and `dpkg --audit` are what make it run. The install's own deadline was raised
  from 5 to 15 minutes, and the process is stopped with `TERM` first so dpkg stops at a package boundary.
- **The version skew is loud.** `xdesk-update` prints `xdesk-update: result=up-to-date|updated|repo-behind found=N
  need=N`, and the app reads it into its log (`xdesk-update: core N, this app needs N`; `cmd update` answers with
  `update exit= found= need=`). `linux/check/check-need.sh` fails a release whose `NEED` is ahead of the tree's
  `xdesk-core` (`--published` also checks the repository).
- **Settings reset clears the home.** Reset and removal both require a manual backup beforehand.
  The adb-only reset keeps the home. `linux/check/install-check.sh --reset` exercises only that recovery path.

## Reading it from adb

The debug receiver (`io.github.n2ray.xdesx.BUILTIN_LINUX`) is registered in **release** builds too: it asks for
`android.permission.INTERACT_ACROSS_USERS_FULL`, which only shell and the system hold, and the acceptance scripts have
no other way in.

```sh
A="-s <serial> shell"
adb $A am broadcast -a io.github.n2ray.xdesx.BUILTIN_LINUX --es cmd status   # logcat -s BuiltinLinux
adb $A am broadcast -a io.github.n2ray.xdesx.BUILTIN_LINUX --es cmd install   # the system (the desktop is the app's)
adb $A am broadcast -a io.github.n2ray.xdesx.BUILTIN_LINUX --es cmd stop      # the system's session; the desktop stays
adb $A am broadcast -a io.github.n2ray.xdesx.BUILTIN_LINUX --es cmd reset     # back to the image, /home/xdesk kept
adb $A am broadcast -a io.github.n2ray.xdesx.BUILTIN_LINUX --es cmd update    # xdesk-update, exit and versions logged
adb $A am broadcast -a io.github.n2ray.xdesx.BUILTIN_LINUX --es cmd repair    # finish an interrupted dpkg
adb $A am broadcast -a io.github.n2ray.xdesx.BUILTIN_LINUX --es cmd kill-x    # kill only the desktop's X server
adb $A am broadcast -a io.github.n2ray.xdesx.BUILTIN_LINUX --es cmd clear-cache
```

Those are the commands and nothing else: each one is there because an item of `linux/check/lifecycle-check.sh` or
`install-check.sh` runs it, so the debug surface cannot grow past what is actually checked. The **desktop** has no
command of its own, because it is not this class's: opening the app starts it (`am start -n
io.github.n2ray.xdesx/com.termux.x11.XdesxActivity`), and that is the only start there is — a desktop that ended by
itself is restarted by the user, not by the app.

`cmd status` logs one line (`Log.i("BuiltinLinux", "status …")`) with only the fields those items assert:

```
state= installed= error= desktop= sessions= procs= rss_mb= wake= phantom= battery= ssh= sshpids= cpu=
pkgs= core= dpkg_bad= dpkg_journal= mesa= gpu= home=
```

`state=` and `desktop=` are the app's own desktop (`SessionProcesses.desktop`: RUNNING; and its panel: drawn),
`sessions=` the system's sessions (0 or 1), `battery=` the Doze exemption as the app reads it, `ssh=` the SSH switch and
`sshpids=` the SSH server's own processes: a stop keeps those (the way in without a screen), and item i of the lifecycle
check tells them from a leak by those pids rather than by a name.

`linux/check/lifecycle-check.sh` and `linux/check/install-check.sh` read it, and each of their items names the
must-have it stands for.
