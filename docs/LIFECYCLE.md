# Lifecycle and install: what keeps the desktop alive, and what may end it

Two subsystems, one question each: *what may Android do to a running desktop*, and *what happens when an install is
interrupted*. This page is the map; the code it describes is `Background`, `XdeskWake`, `InstallService`,
`SystemHealth`, `BuiltinLinux`, `XdesxLinux`, `LinuxService`, and the acceptance scripts in `linux/check/`.

## Who may (re)start what

| Event | What runs | Why |
|---|---|---|
| The user starts the desktop | `BuiltinLinux.start()`; `desktop_wanted=true` is saved | — |
| The user stops it (page, notification) | `stop()`; `desktop_wanted=false` | The user's decision is not undone by anything |
| A Linux program is opened from the panel | `XdesxLinux` starts the app session; a running desktop ends first (`BuiltinLinux.endForAppSession()`, `desktop_wanted=false`) | One system, one session — see below |
| The X server dies mid-session | Reported to the UI (≤5 s), the rest of the session ended with it, **never restarted** | Restarting a dying X hides the bug behind a black screen (bc5943b7, f1ad882e) |
| The session of the desktop exits by itself (crash, logout, a program that ends it) | Reported as STOPPED at once, the X server and the video helper it left are ended, **never restarted** | The same rule as X dying: an X server alone is a screen with nothing on it, and beta.48 spent a whole run calling that RUNNING |
| Android kills the app (cleaner, memory, phantom processes); then the app starts again | `resumeAfterKill()`: the desktop starts again, an interrupted install continues | One relaunch restores the session (must-have 8d). Only when `desktop_wanted` is still set — a stop cleared it |
| The app session's X comes up and its panel asks to be warmed (`linux-warm`) | `XdesxLinux` starts the base session **only when nothing runs** (`state == STOPPED`) | The app's own start (`XdesxActivity` → `XdesxRuntime`) must not end the desktop `resumeAfterKill` just restored: warming a desktop is warming the session it already is |
| `am broadcast … --es cmd start` (adb) | `start()` | The acceptance scripts' way in |

Nothing else ends the desktop: with the screen off it keeps running (must-have 8c is "no wake lock of ours", not "nothing
runs"), and ending a session nobody is watching is a product decision that is not this app's to make.

`stoppedByUserRecently()` (20 s window, kept from 0.3.8) is what tells a deliberate end from a crash, and
`resumeAfterKill` never starts a desktop the user ended.

## One system, one session

The app has two products on one Ubuntu system — the XFCE desktop (`BuiltinLinux`, X at `:1`) and Linux programs opened
as their own windows (`XdesxLinux`, the guest's programs on xdesk's X at `:19`, with a guest base session for sound, the
microphone, the cameras and the portals). Both start a container session, and both start it over the **same** rootfs,
`/dev/shm`, `/home/xdesk` and package database. Two of them at once is two sound graphs over one runtime directory, two
`apt` writers over one dpkg, and two xfconf writers in one home; on the test phone both ran and nothing said so
(survey 8.2).

So there is one session, and `BuiltinLinux` owns it — it owns the rootfs, the home, `/dev/shm`, the install and SSH.
Both directions end through `stopNow()`:

- the desktop's start ends everything of ours already (it deletes the X socket and the launch pipe and kills what was
  running), which also ends a running app session;
- the app session's start calls `endForAppSession()` first: it ends the desktop the way a user stop would (SSH kept if
  it runs on its own, `desktop_wanted` cleared so nothing brings it back) and returns before the new session starts.

"The session's processes" is not a name list: a session is the trees of the Burrow loaders the app started for the
system — every orphan of the container ends up in one of them (a loader is a subreaper) and SIGTERM to a loader ends its
whole tree (`main.c` `kill_tree`) — plus the desktop's X server and the app's video helper, which are restarted with it
(`BuiltinLinux.ours()`). A guest program cannot be identified by its own `/proc` entry on Android: its command line is
the guest's (`pipewire`, `sh` — names the app's own shell uses too), and `/proc/<pid>/exe` of another process cannot be
read (app processes are not dumpable), so the loaders are what is asked for, by the command line the app gave them. The
rules are `SessionProcesses`, a decision over a process table, so a JVM check (`lorie-app/src/test/lifecycle`) replays
the tables a phone actually had. The app's own shell — `XdesxRuntime`'s `:19` desktop and its windows — is deliberately
not among them: that is the app, not the session, and nothing would start it again.

**The desktop is its X server and its session both.** An X server alone is a screen with nothing on it — black but for
the pointer — and that is exactly what beta.48 left on the phone after a lifecycle run: the session of the desktop had
ended, the X stayed, `sessions=1` and `state=RUNNING` were reported for as long as nobody looked, and only a force-stop
brought the desktop back (`resumeAfterKill` needs STOPPED, and a check that only asks for RUNNING passed). So
`running()` is `SessionProcesses.desktopRunning` (the X *and* the session's loader on `:1`, not the SSH server's), and
both processes of a start are watched: when either ends by itself the app says so in `xdesk.log`, ends what is left of
the session and reports STOPPED.

**A command is never dropped.** `start()`/`stop()` take one gate (`begin()`); a start or a stop that arrives while an
install, a start, a stop or the SSH server's own start holds it is kept and runs when that one ends — the last word
wins. Silently dropping it is how a user's stop ended as a running desktop, and how an `adb` start during a start left
the check asserting the state that was there before it.

**The app's own desktop is owned too.** `session.sh` ends its X server, window manager and panel on a signal as well as
on its controller's EOF (before, SIGTERM killed the shell and left the three of them attached to an X nobody controlled);
`XdesxRuntime.close()` closes the pipe *and* signals the shell (a write end inherited by another process of the app can
keep the EOF from ever arriving), and `run()` ends a shell an earlier start left before it starts its own, because
`:19` belongs to one X server: a second shell exits by itself, and the desktop of the earlier start — attached to its own
old X — would be the one left running (beta.48).

`stopNow()` sends them SIGTERM, then SIGKILL after two seconds, and writes what is still there afterwards to
`xdesk.log`. A leftover is not cosmetic: `/tmp` (the runtime directory with the sound server's and the camera's
sockets) is cleared before the next session, so a process that outlived its session is a desktop with no microphone.
`clearSystemTmp()` clears it only when nothing of ours runs at all, so the one stop that leaves something running —
SSH, see below — never has a `/tmp` cleared under it.

The foreground service is part of that: one `LinuxService`, whichever session runs, with the notification naming it and
the microphone and camera types only while it is the app session's. `BuiltinLinux.sessions()` counts the sessions that
run (the desktop and the app session) and is published as `sessions=` in the status line, so
`linux/check/lifecycle-check.sh` can assert "exactly one" on a phone instead of inferring it from service bookkeeping.

## The two Android exemptions (`Background`)

A phone's defaults kill a desktop that nobody is looking at, in two independent ways.

1. **Doze / app standby.** A foreground service keeps the process alive, but Doze suspends the network and the app's
   jobs, which stops downloads and updates. The exemption is the system's own battery-optimisation one, asked for with
   one dialog (`REQUEST_IGNORE_BATTERY_OPTIMIZATIONS`); the app *reads* whether it is in force
   (`PowerManager.isIgnoringBatteryOptimizations`, published as `battery=ON|OFF` in the status line) and offers the
   dialog on one screen: **性能与电源 › 后台与电量** (settings › 性能与电源 in the panel), which says 已开启 / 未开启.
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

## The wake lock (`XdeskWake`)

One `PARTIAL_WAKE_LOCK` named `xdesk:work`, with named reasons: `INSTALL` (an install or reset is writing to disk),
`TRANSFER` (a download is in flight), `AUDIO` (an `AudioTrack` is actually playing), `KEEP_AWAKE` (the user's switch in
the running notification, for SSH). Nothing else holds the CPU: a desktop that merely runs does not, so with the screen
off the phone reaches `mWakefulness=Asleep` (must-have 8c), while a download or a download's install keeps it awake
instead of pausing at 40%.

`LinuxService`'s old private wake lock is now `KEEP_AWAKE` in the same place, so `dumpsys power` has one answer and
`linux/check/lifecycle-check.sh` item c can assert "no wake lock of xdesk with the screen off" without exceptions.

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
  app start continues from the byte reached (`download: resuming at N MB` in `xdesk.log`).
- **A killed update cannot leave a half-configured dpkg.** Before an install and before every start, the app writes
  `xdesk-repair` into the system and runs it as root (`dpkg --configure -a`, then `apt-get -f install` when needed); a
  marker in `/var/lib/xdesk/installing` and `dpkg --audit` are what make it run. The install's own deadline was raised
  from 5 to 15 minutes, and the process is stopped with `TERM` first so dpkg stops at a package boundary.
- **The version skew is loud.** `xdesk-update` prints `xdesk-update: result=up-to-date|updated|repo-behind found=N
  need=N`, and the app reads it into its log (`xdesk-update: core N, this app needs N`; `cmd update` answers with
  `update exit= found= need=`). `linux/check/check-need.sh` fails a release whose `NEED` is ahead of the tree's
  `xdesk-core` (`--published` also checks the repository).
- **Reset == fresh, home kept.** The page's reset is `reset(true)`: image re-unpacked, core reinstalled, `/home/xdesk`
  untouched; `linux/check/install-check.sh --reset` compares the home and the package count before and after.

## Reading it from adb

The debug receiver (`io.github.n2ray.xdesk.BUILTIN_LINUX`) is registered in **release** builds too: it asks for
`android.permission.INTERACT_ACROSS_USERS_FULL`, which only shell and the system hold, and the acceptance scripts have
no other way in.

```sh
A="-s <serial> shell"
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd status   # logcat -s BuiltinLinux
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd start
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd install --ez start 1   # install, then a desktop
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd stop
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd reset    # back to the image, /home/xdesk kept
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd update    # xdesk-update, exit and versions logged
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd repair    # finish an interrupted dpkg
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd kill-x    # kill only the X server
adb $A am broadcast -a io.github.n2ray.xdesk.BUILTIN_LINUX --es cmd clear-cache
```

Those are the commands and nothing else: each one is there because an item of `linux/check/lifecycle-check.sh` or
`install-check.sh` runs it, so the debug surface cannot grow past what is actually checked. `start` also takes
`--ez measure 1`, which turns on the native request timings (`TERMUX_X11_MISURA`) for decoder measurements.

`cmd status` logs one line (`Log.i("BuiltinLinux", "status …")`) with only the fields those items assert:

```
state= installed= error= wanted= desktop= sessions= procs= rss_mb= wake= phantom= battery= ssh= sshpids= cpu=
pkgs= core= dpkg_bad= dpkg_journal= mesa= gpu= home=
```

`battery=` is the Doze exemption as the app reads it, `ssh=` the SSH switch and `sshpids=` the SSH server's own
processes: a stop keeps those (the way in without a screen), and item i of the lifecycle check tells them from a leak
by those pids rather than by a name.

`linux/check/lifecycle-check.sh` and `linux/check/install-check.sh` read it, and each of their items names the
must-have it stands for.
