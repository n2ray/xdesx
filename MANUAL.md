# xdesx manual

<p align="center"><img src="docs/img/hero.svg" width="760" alt="A monitor showing xdesx's Launchpad, the phone beside it as a touchpad, a keyboard and mouse in front"></p>

**Put Android apps on the big screen from your phone, with no root.** Install one APK, activate it once, connect a screen, and your Android apps run full screen on it, with the phone as touchpad and keyboard. The display's home is the same launcher as on the phone, and resting the pointer on the bottom edge raises a dock, so it feels much like a computer. From there you can add Linux desktops through Termux, bring Mac windows and the Mac desktop onto the display, cast over Wi-Fi to another Android device, use xdesx on a Mac as the big screen, or use any browser as the display. With a gamepad, or a keyboard and mouse, and a cloud gaming app such as GeForce NOW, the phone becomes a [game console](#games-the-phone-as-a-game-console) on the big screen.

| Screen | How it connects |
|---|---|
| Monitor, portable screen or dock | USB-C video output, the lowest latency |
| Car | Android Auto, parked only (experimental) |
| Projector, TV box or old phone | Wi-Fi, to xdesx Receiver |
| Mac with Apple silicon | USB or Wi-Fi, with the [xdesx Mac app](#mac) and the Mac's keyboard and mouse; Mac windows and the Mac desktop also come to the display |
| iPad, laptop or smart TV | Any browser, nothing to install there |

**[Website](https://xdesx.app/)** · [中文手册](MANUAL.zh-CN.md) · [Back to the README](README.md) · The Linux desktop is based on [Termux:X11](https://github.com/termux/termux-x11) ([upstream README](README.upstream.md)) · GPL-3.0 · [Built by me and Claude](#built-by-me-and-an-ai)

> **Status:** an early personal project that works daily on one device, the European (EEA) Xiaomi 15 Ultra (model 25010PN30G, Snapdragon 8 Elite, HyperOS 3, Android 16, locked bootloader). It has not been tried anywhere else, including the Chinese version of the same phone. Other phones and ROMs may behave differently. The UI follows the system language: English, or Simplified Chinese when the phone is set to it. On Android 13 and later you can also pick the language in xdesx's settings. Reports from other devices are very welcome.

## Quick start

Android 11 or newer (only tested on Android 16). No root, no computer and no other app needed.

### 1 Install the app

Download `xdesx.apk` from the [releases](https://github.com/n2ray/xdesx/releases) page and install it. If your file manager reports "app not installed", use `adb install -r xdesx.apk`; on Xiaomi phones, first turn on **USB install** in Developer options.

From v0.2.0 the APK is signed with xdesx's own release key. v0.1.x used upstream's public test key, so Android refuses to update it: uninstall the old xdesx first.

### 2 Activate it once

Android doesn't let normal apps send input to other apps, so xdesx starts a small service of its own through wireless debugging. Open xdesx and follow its activation page:

1. Connect to Wi-Fi. It is only needed while activating, and the phone's own hotspot probably doesn't count.
2. In Developer options, turn on **Wireless debugging** and tap **Pair device with pairing code**.
3. Type the 6-digit code into xdesx, in its notification or on its activation page.
4. Allow the overlay permission when xdesx asks, so it can draw a cursor on the display.

On Xiaomi phones, also turn on **USB debugging (Security settings)** in Developer options and allow the permission to get installed apps. Already using [Shizuku](https://shizuku.rikka.app/)? xdesx can use it instead. A reboot needs activation again.

### 3 Connect a screen

Connect a monitor with a USB-C to HDMI cable or dock, and open **xdesx**. The phone needs **video output over USB-C** (DisplayPort Alt Mode): if plugging in a monitor mirrors the screen, it qualifies. Then tap an app. Nothing starts until you choose.


### Then add what you want

- [Linux desktops](#linux-desktops-with-termux), through Termux, added in **Add device › Linux**
- [Mac windows and the Mac desktop](#mac), paired as a device, and [a Mac as the big screen](#mac); or a Mac's own desktop through macOS's Screen Sharing, with nothing installed on the Mac
- [Another Android device as the display](#wireless-display), over Wi-Fi with xdesx Receiver
- [Any browser as the display](#web-display)
- A car through Android Auto, parked only (see [What you get](#what-you-get))

## Android apps on the display

The external display's home is the Launchpad: the same switchboard as the list on the phone, one model shown in two places. It has tabs for running items, favourites, the phone and every device, and the two screens share the current tab and search (search reaches every device, pinyin initials included). Rest the pointer on the bottom edge to open the dock over any content — Android apps, Linux and Mac — and move away to close it.

Tap an app in the launcher to run it on the external display. Physical keys and mouse go to the external content by default; Ctrl+Alt+M gives them to the phone for the current content, and again gives them back. With a mouse attached, the phone stays on the launcher and its touchpad is available from the top row; without a mouse it opens the touchpad.

Long-press any item on the phone, or right-click its icon on the display, to open its card: open, close, hide, favourite and its own settings, all in one place (the card opens on the phone). The item that is on the display has **Open the Launchpad** instead of Open: the Launchpad appears over it without ending it. Icons of other devices' items carry a small badge (a display for a Mac, `>_` for Termux, a proot or chroot's initial), so you can tell them apart in favourites and the docks.

- **Activation, with no other app.** Android does not let normal apps inject input into other apps, so a small service of this APK runs as the shell user. It reads `/dev/input` and injects events. xdesx starts it itself through wireless debugging (Android 11 or later). You turn on wireless debugging and enter the pairing code once, in the notification or on xdesx's activation page. Then xdesx starts the service whenever it opens with wireless debugging on. Termux sessions need none of this.
  - Activating needs a Wi-Fi connection: Android switches wireless debugging off without one, and the phone's own hotspot probably does not count. Once the service runs, Wi-Fi can go away.
  - A reboot needs activation again. If the service managed to give xdesx the `WRITE_SECURE_SETTINGS` permission, xdesx turns wireless debugging on when you open it with Wi-Fi connected, and off again once the service runs. Otherwise, it says what to do. Some systems refuse that permission.
  - Do not turn off USB debugging or developer options while it runs.
  - The service stays running after you end xdesx, holding no input, sound route or display setting, and only xdesx's uid can call it. It stops at a reboot, when xdesx is updated or removed, or with **Stop built-in service** in the settings.
  - xdesx's key stays paired until you revoke it in the developer options. With wireless debugging on, that key can open a shell on the phone, as for any paired device.
- **[Shizuku](https://shizuku.rikka.app/) still works.** If it is running and has allowed xdesx, xdesx uses it instead and the service runs through it, as before.
- **Needs the overlay permission,** because Android keeps its own pointer on the phone and xdesx draws a cursor on the display.
- **Switchboard and docks.** The switchboard is one model with three faces: the list on the phone, the Launchpad grid on the display (the home when nothing is on it), and the docks. Search is by name or package across every device. Dual apps (a clone profile, as HyperOS makes them) and work profile apps are listed too, marked "(dual)", and start and close on their own. The star on a row adds it to favourites, and the docks show the item on the display, the previous one, your favourites and **All** (the Launchpad over the content). One tap switches what is on the display without going back to the chooser. An app that is already running comes to the front with its state. A desktop keeps running behind an app and an app's task stays behind a desktop, as long as Android does not close it. Desktop audio is silent while an app is in front.
- **Cursor in RustDesk.** During a remote session xdesx's cursor is a small faint dot over the remote picture, so it stays out of the way of the remote cursor but still shows on RustDesk's own screens. It is the normal cursor over the toolbar and for a few seconds after a toolbar click. It detects a session from a window flag seen in one version. If that is wrong, turn on the setting to always show the cursor.
- **Android Back.** The **Back** key sends Back to the app on the display, for apps that rely on the edge swipe, and a mouse's side buttons send Back and Forward. In a RustDesk session the side buttons keep going to RustDesk. If Back leaves no app on the display, the list opens. It also goes to an app that Back uncovers.
- **Two input modes, per app, and the cursor shows which.** **Mouse & keyboard** has xdesx's black arrow and is keyboard and mouse: the phone's touchpad, buttons and keys, and a physical mouse and keyboard. **Touch** is for apps and pages that only listen to touch, and has a rounded black arrowhead, which hides when still, so you can keep watching the big screen: one finger moves the cursor, a tap is a tap at the cursor, tap then press and slide is a drag, and press and hold is a long press. Two or more fingers, up to five, are real fingers placed around the cursor, with a dot on the display for each, so pinches and swipes pass through. A physical mouse then acts as fingers: left as one, right as a long press at the cursor (an app's menu), and the wheel as a swipe. xdesx remembers the mode per app, the default is Mouse & keyboard, and RustDesk stays at Mouse & keyboard.
- **Full screen touch area.** An icon in the touch area's corner makes it the whole phone screen, with the system bars hidden, and xdesx remembers this. Small translucent corner icons give Back and the keyboard, and leave full screen, as does the phone's Back. In Mouse & keyboard mode the left and right buttons go away, since tap, two-finger tap and hold-to-drag cover them.
- **Keyboard.** Apps raise the phone's soft keyboard on the phone. The display's input method setting changes only while a physical keyboard types on the display, and is put back when it returns to the phone, when the session ends, or when the service dies.
- **Home and dashboard.** When nothing is on the display it shows the Launchpad — the switchboard grid, the same as the phone's list, with its own pointer and search — over a dashboard with a clock and status. **End xdesx** removes it, and mirroring returns.
- **Ending the session.** The display stays as it is until you end xdesx with **End xdesx** (in the settings), or by swiping it away from recent tasks. Then apps on the display move back to the phone, not closed, the display returns to mirroring, input is released, and the sound route and interface size are reset. A Termux desktop keeps running without its window, and the launcher shows it as running. Moving apps needs the injector service. Without it they stay on the display, and xdesx says so. Going to the launcher or to the home screen ends nothing: taken input stays taken, and Ctrl+Alt+M still works.
- **xdesx never restarts a desktop by itself.** If the X server stops, the launcher says so and the session can be started again with a tap.
- **Interface size.** The screen's **Size** setting sizes xdesx's own screens — the Launchpad, the docks, the cursor — and X and Mac contents; **Android apps' interface size** applies only to Android apps. It sets the default density from 120 to 220 dpi while an Android app is on the display, remembered per physical display. An app can have its own number on its card, which applies before it starts and whenever you switch to it. Density only changes when the value differs, because apps reconfigure. The cursor keeps its size, set from the display's height. It is reset when the session ends, so mirroring is normal again. While a Termux desktop is shown, the display uses a separate number, 168 dpi by default and set in the same place. It only sizes Android's windows there, such as the input method's candidates; the desktop has its own DPI setting. On HyperOS a cleared density falls back to the phone's own, so xdesx sets the display's own value instead. It needs the injector service.
- **RustDesk's input relies on its internals.** Flutter breaks drags from normal mouse events there, so xdesx sends button changes as hover events, and guesses when a click is meant for RustDesk's own toolbar. A RustDesk update may break this. Packages with their own method are listed in `AppInputProfile.java`. Everything else gets normal Android mouse events.
- **The phone keyboard can only send what a keyboard can type.** Chinese and other IME text does not reach Android apps.

## Games: the phone as a game console

Open a cloud gaming app such as **GeForce NOW** on the display, connect a gamepad, and the phone is a game console on the big screen. Gamepads go straight to the app. For games played with a **keyboard and mouse**, press **Ctrl+Alt+G**: xdesx lets go of them and the app gets the real keyboard and mouse, so mouse look, WASD and every key work as on a PC. Press Ctrl+Alt+G again, or touch the phone, to give them back to xdesx.

- Tried with GeForce NOW on the test phone: a Bluetooth gamepad, and a keyboard and mouse with Ctrl+Alt+G, smooth on a USB-C display and over Wi-Fi to xdesx Receiver on a projector.
- The same should work for Steam Link, Moonlight and other apps that want the real keyboard and mouse; they have not been tried yet.
- The keyboard and mouse must be connected to the phone (Bluetooth or USB). The picture can go to any screen xdesx drives.
- While Ctrl+Alt+G is on, the Dock, the notification centre and xdesx's other shortcuts wait until you leave it. Details in [GAMING.md](GAMING.md).

**No gamepad? The phone is one.** Tap **Gamepad** at the top of xdesx's phone screen while an Android app is on the display: the phone turns sideways into a gamepad (two sticks, d-pad, ABXY, bumpers, triggers, Back, Start, Home). The game sees a real wired Xbox 360 controller, so it works in any app that takes a gamepad, GeForce NOW included. Edit the layout from its ⋯ menu: drag, resize, hide, fade; keep several layouts, and each app gets the one it used last. Back leaves the gamepad. Android apps only. Details in [GAMEPAD.md](GAMEPAD.md).

## Linux desktops with Termux

Optional, and Android apps need none of it. The phone's own apps are there from the first start; Linux desktops are devices you add on demand. In xdesx, open **Add device › Linux** and add Termux (and any proot or chroot environment the `xdesx` command knows). xdesx asks for Termux's permission to run commands there. Each environment then gets its own tab with its apps; there is nothing to connect, the lists are always there.

This part needs [Termux](https://github.com/termux/termux-app). Run this in Termux:

```sh
curl -fsSL https://raw.githubusercontent.com/n2ray/xdesx/main/xdesx/install.sh | bash
```

The installer asks before it turns on `allow-external-apps` (Termux's switch that lets other apps run commands): it explains, and waits for a `y`. It also asks before upgrading all of Termux (`pkg upgrade -y`) and before installing Turnip, Mesa's Adreno Vulkan driver: with no terminal to ask on, the answer is No and it prints the command to run instead. It installs the packages xdesx itself needs (a window manager among them) after saying which on one line, then installs the `xdesx` command and its loader, looks for desktops and proot-distro containers you already have (without clearing your list of removed ones), and downloads the app, which you can ignore if it is already installed; the copy in Downloads may be deleted after installing it.

It installs the newest stable release. For the beta: `curl -fsSL https://raw.githubusercontent.com/n2ray/xdesx/main/xdesx/install.sh | XDESX_VERSION=beta bash`. The install line xdesx copies for you always names the app's own version, so app and command match.

No desktop is needed: the programs you install (`pkg install firefox`, or inside a proot container) open one by one. A container or desktop you install later shows up in xdesx by itself. Want a whole desktop too? For example: `pkg install xfce4 xfce4-terminal`.

- `xdesx doctor` checks the setup and says how to fix what it finds: missing packages, sound, GPU (hardware or software rendering, per environment), fonts.
- `xdesx update` updates the command along its line (a beta stays on betas until the next release); `xdesx update beta` or `xdesx update stable` switches lines. When the command is older than the app, xdesx offers **Update command** itself.
- When a program does not open, xdesx says why: not installed, a missing library, a crash, no display, or a GPU failure (it then tries once more with software rendering).

> Please read scripts before piping them to a shell: [install.sh](xdesx/install.sh).

If xdesx finds no Termux, the Termux tab and the add page offer **Install xdesx in Termux**: it copies the install line and opens Termux, and you paste and press Enter. If you later remove Termux or reinstall it, xdesx notices and tells you, and forgets everything it knew of the old one: environments, sessions, added devices, hidden items, Linux favourites and recents, and the program list. Add the new Termux again to start over.

A Linux environment is a local device: its apps are always listed, and opening a program starts a light X on demand (X, the window manager, no panel or desktop). Only **Whole desktop**, first in every Linux tab, starts the desktop session. **Stop** — on the device row and its settings — ends the X server all environments share, after a confirmation when windows or a desktop are running.

xdesx's lifetime is separate from any desktop. Opening or swiping away xdesx never starts or stops XFCE. A Termux desktop is one entry in the launcher, and you start and stop it yourself.

xdesx only provides the display. Anything that can reach its X socket can show up on it.

```sh
xdesx x                 # start only the X server and audio
xdesx run CMD...        # run any program on the display
xdesx setup             # look for desktops in Termux and proot-distro
xdesx list              # list sessions, * marks the default
xdesx use NAME          # choose the default session
xdesx start [NAME]      # start a session
xdesx switch NAME       # stop the current session and start another, the window stays
xdesx add NAME 'CMD' [--root DIR] [--launch 'PREFIX']   # add your own session
xdesx rm NAME           # remove a session
xdesx status            # what is running
xdesx stop              # stop everything
xdesx envs              # the environments (Termux, each proot or chroot) and their sessions
xdesx apps              # the programs xdesx can open one by one (.desktop files)
xdesx launch SCOPE/ID   # open one of them, e.g. termux/org.xfce.mousepad
xdesx start NAME+apps   # a session with only the window manager, no panel or desktop
xdesx keyboard layout NAME   # the keyboard layout of xdesx's X, e.g. de-nodeadkeys; auto to forget
xdesx ime               # whether an input method runs on the display (read-only)
```

A session is a start script, `~/.config/xdesx/sessions/NAME.sh`: xdesx runs it to start that desktop on the external screen, and nothing else reads it, so your own `startx.sh` stays as it is. It is yours to edit, `xdesx setup` never overwrites it; the comments at its top say what xdesx sets before it runs (`DISPLAY` and the sound variables: leave those alone) and what you may add (language, your input method and its variables, anything to run first). In xdesx, Settings › Devices › your Linux device › Linux desktops opens it in an editor in Termux.

Programs of a proot-distro session are found in its system and run in it. For a chroot session, `xdesx add NAME 'CMD' --root DIR --launch 'PREFIX'` writes `NAME.root` (one line: the path of its root; xdesx warns when it cannot read it, e.g. under `/data/local`, but writes it anyway) and `NAME.launch` (a script that runs `PREFIX` with the arguments it is called with — `--launch 'chroot DIR'` for a plain chroot — and passes `DISPLAY` and the other variables on) next to `NAME.sh`.

| Environment | How to connect |
|---|---|
| Termux | Found by `xdesx setup`, or `xdesx run xterm` |
| proot-distro | Found by `xdesx setup`. By hand: `xdesx add box "proot-distro login ubuntu --shared-tmp -- env DISPLAY=:9 PULSE_SERVER=127.0.0.1 PULSE_SINK=xdesx PULSE_COOKIE=/tmp/xdesx-pulse-cookie dbus-launch --exit-with-session startxfce4"` |
| Plain proot | Bind `$PREFIX/tmp` to `/tmp` and set `DISPLAY=:9` |
| chroot (root) | Bind `$PREFIX/tmp/.X11-unix` to `/tmp/.X11-unix` in the chroot, set `DISPLAY=:9`. Little tested so far |

xdesx's X server runs on display `:9`; the official Termux:X11 and your own `startx.sh` use `:1`, so they no longer collide. `XDESX_DISPLAY=:N` picks another number. xdesx only changes the X server it started itself (`x_is_ours`); if another X answers on that display, `xdesx start` refuses and says so.

GPU acceleration is optional and only set up for Termux on Adreno: the installer asks before adding Turnip, Mesa's open Vulkan driver, and Mesa then runs OpenGL on the real GPU through zink, falling back to software rendering on GPUs too old for Turnip. If you say no, it prints the command instead; without it the desktop uses software rendering. Inside proot or chroot, expect software rendering unless you configure Mesa there yourself. That is fine for debugging, not for games.

Audio from proot and chroot reaches the app through PulseAudio on `127.0.0.1`.

### Starting from the app

The launcher lists each device's programs, and tapping one starts it — the light X first, if needed — which needs permission to run commands in Termux. xdesx asks for it when you add Termux; to allow it later:

```sh
xdesx enable-app-start
```

This sets `allow-external-apps = true` in Termux, so apps can ask to run commands there. Each app also has to be granted the permission, and xdesx asks the first time it runs a command.

**Whole desktop**, first in every Linux tab, is the only thing that starts the desktop session. A session that is already running is marked in the launcher. Tapping it reattaches without restarting anything. Its **Stop** button, or **End Termux desktop** in the settings, is how you stop it, because leaving xdesx does not. `xdesx stop` also works.

### Input method and keyboard layout

A physical keyboard types into Linux through the input method of the X side when one runs there. That input method is your own: start it in your session like any other program (for example fcitx5 in Termux, with your own `XMODIFIERS`, `GTK_IM_MODULE` and fcitx5 profile). xdesx does not start, stop or configure it, and writes nothing in `~/.config/fcitx5`. When one runs on the display, the phone's keyboard types into X as keys and it composes, with its candidates on the external screen, at the text — Termux, proot and chroot programs alike. `xdesx ime` (and `xdesx status`) only reports whether one is running. Without one, the phone's input method composes and the finished text is sent through xdesx's text channel; that always works. Each Linux device page has the switch **Keyboard types with the phone's input method**, and says under it whether an input method runs on the X side now.

The keyboard layout of xdesx's keyboard is remembered: `xdesx keyboard layout NAME` (an XKB name such as `us`, `de`, `de-nodeadkeys`; `auto` to forget it; `xdesx ime layout` is the same command), also set from the row on the Linux device page. It is set with `setxkbmap` on xdesx's own X server, at X start and when changed, and never on another X answering on the same display. A fresh X server starts with `us`, so a non-US keyboard needs this once. Your fcitx5 profile is not edited.

## Built-in Linux: where your files are

xdesx runs Ubuntu inside the app, and its disks are three places with three different rules. Knowing which is which is the difference between "my work is safe" and "my work is gone".

| Where | What it is | Keeps |
|---|---|---|
| `/home/xdesx` (`~`) | A real Linux filesystem (f2fs) on the phone: symlinks, hard links, owners, modes, `.git`, virtualenvs, `node_modules`, Steam libraries. | A **reset** keeps it. **Remove everything** deletes it (after copying it out, below). Uninstalling xdesx deletes it. |
| `/mnt/xdesx` (`~/xdesx`) | Android's shared folder, `Android/data/io.github.n2ray.xdesx/files/shared`, also visible in Android's Files app as **xdesx**. | Uninstalling xdesx deletes it. It is **not** a Linux filesystem: no symlinks, no hard links, no owners, no extended attributes, and every file is `u0_a...:ext_data_rw`. |
| `/mnt/phone` | The phone's own storage (`/storage/emulated/0`), read and written as it is. | Everything. It appears only when xdesx has **All files access** (Android 11 and later: Settings › Apps › xdesx › Permissions), and only in a desktop or SSH session. |

Rules that follow from that table:

- **Work in `~`.** A document opened from `~`, saved from LibreOffice, and reopened tomorrow is safe across resets. `git clone`, `python3 -m venv`, `npm install` and a Steam library belong there too: `/mnt/xdesx` cannot hold them (no symlinks or hard links, and every file has the same owner), which is why they were never meant to live there.
- **`/mnt/xdesx` is the bridge, not the archive.** It is how a file gets from Android (Files, Gmail, a download) into Ubuntu and back: save there, open it in Android's Files; share from Android into it, open it in Ubuntu. Keep copies of what matters in `~` or on the phone.
- **`/mnt/phone` is the phone itself.** It is the right place for photos and downloads the phone already has, and the only place a backup can go that an uninstall cannot take with it.
- Hard links and symlinks in `~` are real: `ln a b` gives two names for one inode (`st_nlink` 2), `mv` and `rsync -H` keep them, and no `.l2s` bookkeeping is visible. On the shared folder both fail, by design, with `EPERM`.
- **Back up before you remove.** **Back up my files** on the device page copies `/home/xdesx` to `xdesx-backup-<date>` on the phone's storage (`/storage/emulated/0`, or the shared folder when the app may not write there), and **Remove everything** runs the same copy first. A reset keeps the home and needs no backup.

### Upgrading an install from before 1.0.0

Until 1.0.0 the product was called **xdesk**. The app upgrades in place (same package, so `~` and the system are kept), and the first start after the upgrade renames what the old name had put into the system:

- The Ubuntu user is now `xdesx` (the same uid 1000). `~` is `/home/xdesx`, and `/home/xdesk` stays as a **symlink** to it, so absolute paths an app wrote — Steam's libraries, a desktop file, a browser profile, a launcher in `~/.local/bin` — keep working.
- The system package is `xdesx-core`; it replaces `xdesk-core` in one step, and the repository and its signing key move to their new address (`n2ray/xdesx-apt`, `xdesx-archive.asc`). The old repository line is removed, so apt cannot be left pointing at a repository that no longer exists.
- Scripts xdesx writes itself (the session, the updater, the SSH server, the audio and camera daemons) are the new names. The Termux command is now `xdesx`: run the install line from [Linux desktops with Termux](#linux-desktops-with-termux) once; it moves your sessions over and removes the old command.
- The name a remote device shows (WeChat's device name, for example) is the phone's own hostname, which the app cannot change: `adb shell setprop net.hostname xdesx` sets it.

### Space

The system, `~`, `/tmp`, `/dev/shm`, the downloaded image and `/mnt/xdesx` all live on the phone's one `/data`, which Android needs too.

- The device page shows the space the system uses and the free space on `/` and on `/mnt/xdesx`; both are the same `/data` figure seen from two mounts (`df` in Ubuntu says so too, because the guest has no mount namespace).
- An install refuses to start without three times the image size free (the image, the new system beside the old one, and the old one until it is renamed), instead of filling the phone and taking everything else down with it.
- `/dev/shm` and `/tmp` are cleared at every session start; while a session runs they are yours to fill, so a runaway program can still fill the phone - `df -h /` in a terminal tells you.

## Network: the phone's network, and what xdesx adds

Ubuntu has no network of its own: it uses the phone's interfaces, addresses and routes. A server you start in Ubuntu is a server on the phone, reachable at the phone's address; `127.0.0.1` in Ubuntu is the phone's loopback, shared with Android's apps.

- **Names** follow the active network. `/etc/resolv.conf` is rewritten at every start and again within seconds of a network change (Wi-Fi, mobile, a VPN, Tailscale), with that network's DNS servers, its search domains and `ndots:2`. A VPN's DNS is what the guest gets while the tunnel is up; split DNS names resolve through it.
- **The guest's own name** is `xdesx` (or what `/etc/hostname` says): `uname -n`, `hostname -I`, `getent hosts xdesx` and Java's `InetAddress.getLocalHost()` all work.
- **IPv6**: when the phone has an IPv6 default route the guest uses IPv6 end to end; when it does not, `/etc/gai.conf` makes IPv4 the first address of a name, so an AAAA answer never costs a wait.
- **Proxy**: when Android has an HTTP proxy for the active network, Ubuntu gets it (`http_proxy`, `https_proxy`, `no_proxy` in the session and in login shells, and `Acquire::http::Proxy` for apt). A PAC file is passed on as `XDESX_PROXY_PAC`; apt does not use it.
- **`ip`, `ss` and `/proc/net`** work: Burrow answers the netlink route requests Android refuses and makes up the `/proc/net` files Android hides, so `ip address`, `ip route`, `ss -ltn` and `netstat` show the truth. The counters in `/proc/net/dev` (bytes, packets, errors) are the one exception: Android does not let an app read them, so they read zero.
- **Loopback is shared, so ports are a policy.** Ubuntu may not connect to the app's own local servers: xdesx's web server (47150), the receiver (7892) and adb (5555) refuse a connection from inside Ubuntu, which cannot be lifted from the app (it is Burrow's `--allow-app-ports`). Everything else on `127.0.0.1` is reachable both ways.
- **SSH** (device page › SSH access) listens on `127.0.0.1` and `::1` only, with keys only and no passwords, until **Allow from the local network** is on; then it listens on every address (both families) and the page lists them, Tailscale's included. `StrictModes` is on: `~` must not be writable by group or others, and `~/.ssh` (0700) and its keys (0600) must stay that way. `MaxAuthTries 3` and a 20 second login grace limit guessing.

## Wireless display

No cable? Install **xdesx Receiver** (`xdesx-receiver.apk` from the [releases](https://github.com/n2ray/xdesx/releases)) on another device on the same network: an old phone, a projector or a TV box, Android 5.0 or later. xdesx then streams a display to it over Wi-Fi, and everything works as on a cable: Android apps, a Termux desktop and the sound. On a tablet or old phone the receiver can also control the phone: in mouse mode its screen is a touchpad, in touch mode you tap where you want, and the phone's own keyboard opens on the picture. A projector or TV box only shows the picture and plays the sound; see [receiver/README.md](receiver/README.md).

1. Open xdesx Receiver on the other device. It shows its name and address and waits.
2. In xdesx, open settings → **Display** → **Wireless display** and choose the receiver. It is found over mDNS; across subnets, use **Enter address** with the address shown on the receiver.
3. The first time, type the 4-digit code shown on the receiver. Paired devices connect without a code from then on.

- **Needs the injector service** (built-in or Shizuku): it creates the display that is streamed. The wireless display has its own session in the service, so apps starting and ending do not touch it, and xdesx makes the display again if the service drops it.
- **Video** is H.264 at the receiver's screen size, capped at 1920 on the long side and to what its decoder handles, at about 12 Mbit/s for 1080p, decoded with low latency. **Sound** is the phone's whole output, captured as PCM and played on the receiver while the phone is silent. It follows the same sound output setting as a cable: system default goes with the display, here the receiver; choosing one of the phone's outputs, e.g. headphones, keeps the sound on the phone. It can be changed while streaming.
- **The receiver's handle** has Back, Home, **Launchpad** — which opens the Launchpad on the display, as the Dock does — and **Switcher** — one step of the app switcher — with the phone's touch settings (natural scrolling, pointer speed, scroll speed) sent over, so it feels like the phone.
- **Stop** from the same settings row, with **End xdesx**, or by closing the receiver.
- Once paired, each side proves it holds the token without sending it. The pairing code, the token issued at pairing, and the picture and sound still travel unencrypted, so pairing keeps other phones from casting by accident but does not protect against someone who can read the network. The protocol is in [receiver/PROTOCOL.md](receiver/PROTOCOL.md).

## Mac

Three ways to use a Mac. The first two bring a Mac window or the Mac's desktop to your display through [Sill](https://github.com/Saffsanity/sill), a Mac with Apple silicon, 0.6.1 or later; the third needs nothing on the Mac at all, only macOS's own Screen Sharing ([the Mac's own desktop](#the-macs-own-desktop-with-nothing-installed-there)).

Pairing (on the phone, in **Add device › Mac**, or settings → **Connect device**) takes the Mac's address and the 12-digit code Sill shows, or scans the QR code in Sill's pairing window, or opens a `sill://` pairing link from the Mac. Or tap **Ask the Mac for a code**, and Sill shows one for you. The Mac needs [Sill](https://github.com/Saffsanity/sill) 0.6.1 or later.

### xdesx on the Mac as the big screen

Shows the phone's picture and sound in a window on a Mac, with the Mac's keyboard and mouse: [download `xdesx-macos-arm64.dmg`](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-macos-arm64.dmg), the same version as on the phone. In my tests it took about 15 to 20 ms from the phone to the Mac over USB.

- **First start:** the app is self-signed, so macOS stops it. Choose **Open Anyway** in **System Settings → Privacy & Security**. Then turn on xdesx under **Accessibility** so that the keyboard can go to the phone. The window says so, and there is no need to restart.
- **Connecting:** with a cable and USB debugging it connects over USB, and back over Wi-Fi when the cable is pulled. Without a cable, pick this Mac under Connect to a receiver in xdesx on the phone. The first time asks for a pairing code.
- **Use:** click the blue handle on the window's right edge for Back, Home, Launchpad, Full screen and Disconnect, as on xdesx Receiver and the web display; they are also in the Phone menu. The trackpad scrolls smoothly, with momentum on the Linux desktop. The app follows the Mac's language (Chinese or English), sizes the picture for Retina screens, and says when a newer version is out (Phone › Check for updates; a beta looks at betas, a stable version only at stable releases). Drop a file on the window to send it to the phone's Downloads, and choose Send to computer in the phone's share sheet to send one to the Mac's Downloads. Text on the clipboard is shared; it can be turned off under Connect to a receiver. On the Linux desktop you type with the Mac's input method, and Control+Space switches it; in Android apps you use the phone's. A Mac keyboard keeps Command as Command.
- **Keys:** Control+Option with Esc (release the keyboard and mouse to the Mac), F (full screen), B (back), H (home), R (overview), D (latency panel), L (low latency).

### Mac windows and the Mac desktop on your display

Pair a Mac as a device and its tab lists the whole desktop, its open windows and its apps; any of them can be the content on the display. A Mac window can be resized to your screen (**Fit to screen**); Sill puts it back when the stream ends. The whole desktop is how you unlock a locked Mac from xdesx, and a Mac locked when you connect says so.

- **Typing.** A physical keyboard on the phone types with the Mac's own input method by default: the keys go to the Mac as keys, the Mac composes, and its candidates show in the Mac's picture, at the text. The per-Mac switch **Keyboard types with the phone's input method** changes that. On a PC keyboard Ctrl works as ⌘, Win as Ctrl, Alt as ⌥.
- **Picture.** **Quick quality** switches Sharp / Balanced / Smooth in one tap — the Mac's own settings, so every device connected to it follows, and Sill's menu on the Mac changes them too. With a Mac on the display, Ctrl+Alt+Q cycles the modes. **Lower quality automatically on a weak link** steps the quality down when the Mac reports that the link cannot carry the picture, and back up after it has kept up for a while. The picture and sound page also shows the **round trip** to the Mac, with advice when it stays high.
- **Sound.** **Play the Mac's sound here (experimental)** is on by default and needs the Mac's own **Send Audio** turned on in Sill; the sound then follows xdesx's sound setting. Muting is per device: **Mute this device**, and pulling the wired or Bluetooth headphones the sound goes to mutes it until you unmute. The sound plays without lip sync.

### The Mac's own desktop, with nothing installed there

macOS's own Screen Sharing, in its high performance mode: the whole Mac desktop as the content on your display, with the Mac's windows, and no app on the Mac. Turn on **System Settings › General › Sharing › Screen Sharing** there, and know the account and its password.

- **Connecting:** settings → **Connect device** → **+ Add device** → **Mac** → **Shared desktop**. The address is the Mac's name or IP on your network, or its Tailscale name away from home; the account is the Mac's short user name. The password is typed on the phone at the first connect and can be kept — encrypted on the phone, unlocked with your fingerprint or screen lock each time. From then on the Mac is a device like any other, and its desktop is a content you can put on a screen.
- **The picture** is one virtual display the Mac creates for you, the size of the screen here (portrait or landscape, HiDPI when that fits the screen's pixels), so the Mac's windows move onto it while you are connected and back when you disconnect. **1920×1080 instead of this screen's size** asks for that size on any screen. HEVC when the phone has a hardware decoder for the size, H.264 otherwise; rotating, or changing the UI size or render %, re-negotiates the display once.
- **Input and clipboard.** The phone is the touchpad and the keyboard: the Mac's pointer, its buttons and the wheel, and keys as the X keyboard lays them out, with Ctrl as ⌘ and Alt as ⌥. On the screen that shows the Mac you can also touch the picture itself, with the same gestures as the phone's own Linux desktop (INPUT.md §3.2): a tap clicks, a finger dragging scrolls with momentum, a long press that lifts is a right click, a long press that moves drags a window or selects text, two fingers scroll and a two-finger tap is a right click (a pinch has nothing to zoom here). Text on the clipboard goes both ways while the session is up; images and files do not.
- **Away and back.** With nothing drawn for a minute the last frame is covered by a black card, and the next tap or key brings the picture back and does not reach the Mac. If the Mac's display went to sleep, the connection restarts its media for you and the picture returns within a few seconds.
- **What is known not to work.** About ten seconds pass from the password to the first picture (the Mac's sharing service is woken, then the picture and sound are negotiated), with a black screen and a text card meanwhile. Any network change ends the session — a Wi-Fi roam, flight mode, a Mac restart or a Mac asleep too long: connect again (a kept password saves the typing, not the wait), and only one connection per Mac exists at a time. The Mac's sound is understood in one format, AAC-ELD 48 kHz stereo; anything else stays silent and xdesx says so. There is no mute switch and no headphone policy on this path (the Mac's sound follows the phone's route, loudspeaker included). The pointer is absolute only, so it is a desktop for documents, not for games.

## Web display

Any device with a browser can be the display: an iPad, a laptop, a smart TV. No app to install. Turn on settings → **Display** → **Web display**; xdesx then serves a page on port 47150 and lists the addresses to open, by network:

- **Wireless:** the phone's Wi-Fi address, or its hotspot's address when the other device joins the hotspot.
- **Wired:** connect a USB cable and turn on **USB tethering** (the row opens the tethering settings). A wired address appears. The delay is lower and steadier than over Wi-Fi. iPad and Mac only speak NCM over USB: tap **USB tethering as NCM** first (it needs the permission the built-in service gives; otherwise run `adb shell settings put global tether_force_usb_functions 1`), then turn tethering off and on.

The first time, the browser asks for a 4-digit code that xdesx shows on the phone; it remembers the phone from then on. You get the picture, the phone's sound, and the browser's mouse, keyboard and touch:

- **Mouse:** your computer's own pointer, at its own speed and with no delay. The desktop's pointer is hidden meanwhile, so the pointer's shape does not change over text or links; it comes back when you use the phone's touchpad, and the computer's pointer is hidden until you move the mouse again. Buttons and the wheel go to the display. Adding `?lock` to the address captures the mouse instead (Pointer Lock, Esc releases it), for games that need relative movement.
- **Touch** works as the phone's touchpad: one finger moves, tap clicks, tap and drag drags, two fingers scroll, a two-finger tap is a right click, three fingers a middle click.
- **Keyboard:** characters are the ones the computer's keyboard really types, so a German Mac keyboard works as itself. Shortcuts go as key codes; on Mac and iPad keyboards Command acts as Ctrl. Text from input methods (Chinese, the iPad's soft keyboard through ⌨) goes as text.
- **Input:** the page's keyboard and mouse work on the display while the page has focus, whether or not the phone has its own. The phone's input method then shows its candidates in the page.
- **Staying on the page:** the blue handle on the right edge, as on xdesx Receiver and the Mac app, opens Keyboard, Back, Home, Launchpad, Full screen, Sound and Disconnect. Launchpad opens the Launchpad on the display. Back is blocked and leaving asks first; the page does not zoom, scroll, select or show menus. In Chrome full screen, Esc and browser shortcuts go to the display too. On the iPad, **Add to Home Screen** opens it full screen like an app.

It shares its machinery with the wireless display, so there is one browser or receiver at a time, it needs the injector service, and xdesx must stay open on the phone. The page is plain HTTP: the pairing token, picture, sound and input are not encrypted, so use it only on networks you trust. To keep it as a window of its own, use the browser's full screen or, in desktop Chrome, a shortcut opened as a window. Video is H.264, decoded with WebCodecs where the browser allows it (localhost, HTTPS) and otherwise with Media Source Extensions, which works on plain HTTP in Safari, Chrome, Edge and Firefox. The page and protocol are in `lorie-app/src/main/assets/web/` and [receiver/PROTOCOL.md](receiver/PROTOCOL.md).

## What you get

- Phone as touchpad: move, tap, two-finger right click and scroll, long press or tap-and-hold to drag
- Soft keyboard with IME text input including Chinese, and a shortcut row (Esc, Tab, Ctrl, Alt, Super, Shift, arrows)
- Physical mouse and keyboard go to the display while xdesx is open, Ctrl+Alt+M moves them back to the phone and again. A physical keyboard types through the input method of the content: your own X-side input method for Linux (fcitx5, if you start it in your session), its candidates at the text on the display, or the phone's input method through xdesx's text channel; the Mac's own for a Mac. Needs the injector service
- Android apps full screen on the display, activated through wireless debugging or Shizuku
- One switchboard: the list on the phone, the display's home (the Launchpad) and the docks are one model, with tabs for running items, favourites, the phone and every device, shared between the screens, and search across every device. Resting the pointer on the bottom edge opens the dock over any content
- Devices added on demand: the phone's own apps come first, then Linux in Termux (each proot or chroot its own device), and Macs, each with its tab, status and settings
- Linux programs as apps, opened one by one with a light X and no desktop, GPU acceleration on Adreno (Turnip, zink) offered by the installer
- Mac windows, apps and the desktop on the display, and xdesx on the Mac as the big screen, with text and files shared; or the Mac's own desktop through macOS's Screen Sharing, with nothing installed on the Mac. See [Mac](#mac)
- Wireless display: the same over Wi-Fi to xdesx Receiver on a projector, TV box or old phone, with sound, and the receiver's handle has Back, Home, Launchpad and Switcher
- Audio output you can switch: phone speaker, HDMI, Bluetooth, USB, wired, or system default. It is one setting for every mode and survives switching. With the injector service running, it sets the system's preferred media device, which covers desktops, Android apps and everything else, and clears it when you return to the chooser or exit. The next session applies your choice again. Without it, this is best effort for desktop audio only: on the test phone it could not bring sound back to the phone speaker while HDMI was connected. It only points output at the device, and says nothing about quality or Bluetooth codecs. If xdesx is killed so hard that it cannot clear the preference, choose system default in xdesx once, or reboot
- Resolution presets, sensitivity, portrait or landscape touch screen, dim the phone when idle
- Survives unplugging the display, switching apps and locking the phone
- Games: cloud gaming such as GeForce NOW on the big screen with a gamepad, and with the real keyboard and mouse after Ctrl+Alt+G. See [Games](#games-the-phone-as-a-game-console)
- Android Auto, parked only (experimental): xdesx appears among the car's apps and shows a clock on the car's screen. From the phone you can run a Linux desktop there, sized to the car's screen, with the phone as touchpad and keyboard, and its sound plays in the car. Android apps (YouTube, Chrome and others) run there too, on a display xdesx makes for them, and the car's touch screen works on them. With an external display also connected, the external display is used

It installs next to the official Termux:X11 and does not touch it. They can run at the same time: xdesx's own X server uses display `:9`, the official one uses `:1`.

## How it works

```
 Phone screen                        External display
┌───────────────────────┐           ┌───────────────────────┐
│ XdesxActivity         │  direct   │ MainActivity (upstream)│
│ touchpad, keys, audio ├──calls───►│ LorieView shows X      │
└───────────┬───────────┘           └───────────▲───────────┘
            │ local port (audio)                │ X11 socket
┌───────────▼───────────────────────────────────┴───────────┐
│ xdesx: X server, PulseAudio                               │
│ Termux, proot, chroot: your desktop or program            │
└───────────────────────────────────────────────────────────┘
```

- **One app, two windows.** The upstream `MainActivity` runs unchanged on the external display. `XdesxActivity` runs on the phone in the same process and calls `LorieView.sendMouseEvent`, `sendKeyEvent` and `sendTextEvent` directly.
- **The X server runs in Termux**, started with a loader built for this app id.
- **Android apps** are started on the display with the injector (`InjectorService`), which runs as the shell user and sends events with `injectInputEvent`. `CursorOverlay` draws the pointer.
- **Audio** goes from a PulseAudio null sink through a socket in Termux's private directory; the X server hands the app a connection to it. The app plays it with `AudioTrack`, which is how it can pick the output device without special permissions. `xdesx` gives every session and program it starts `PULSE_SINK=xdesx`, and never changes the daemon's default sink or moves anyone else's streams, so your other sound keeps playing where it was. Clients in proot or a chroot reach PulseAudio on `127.0.0.1:4713` with the cookie copy; a native TCP module already listening on `127.0.0.1` is reused, and only a module xdesx loaded itself is unloaded when it stops. `xdesx` sets `PULSE_COOKIE` for its sessions and adds it to proot-distro sessions. A chroot or other setup of your own needs `PULSE_COOKIE` set to `$PREFIX/tmp/xdesx-pulse-cookie` as seen from inside it; the copy is 0600, or 0644 when a chroot environment is configured. If passing the cookie is not possible, `touch ~/.config/xdesx/pulse-anonymous` restores the old port without a cookie, which any app on the phone can use to record the desktop sound and control PulseAudio.
- **Wireless display:** the injector creates a public display whose surface is a MediaCodec H.264 encoder, and records the phone's output through `REMOTE_SUBMIX` (`WirelessDisplay`, `OutputCapture`). xdesx connects to the receiver on port 47140 and treats that display as its external display.

Almost all changes live in `lorie-app/` and `xdesx/`, so merging upstream stays simple.

## Troubleshooting

Logs are in `$PREFIX/tmp/xdesx.log`.

| Symptom | Likely cause |
|---|---|
| Waiting forever | You attached to the X display and nothing is running yet. Run `xdesx start`, and check `xdesx status` |
| No Linux device in the launcher | Add it in **Add device › Linux**. Then run `xdesx enable-app-start` and `xdesx setup`, and allow xdesx to run Termux commands |
| Android app list is short | Some ROMs limit what apps can see. On Xiaomi, check the permission to get installed apps |
| Injector service does not start | Check that Wi-Fi is connected and wireless debugging is on, then return to xdesx. It has to be activated again after a reboot. With Shizuku, check that Shizuku is running |
| Pairing fails or the notification takes no input | Keep the pairing dialog open. Enter the code on xdesx's activation page, using split screen or a small window if leaving Settings closes the dialog |
| "Display :9 is used by another X server" | Another X server answers on the display number xdesx uses. Stop it, for example the official Termux:X11 with `pkill -f termux-x11`; or run xdesx with `XDESX_DISPLAY=:9` set to a free `:N` |
| App's start button fails | Run `xdesx enable-app-start` and check the permission |
| Desktop does not fit the screen | It started before the app connected. Open the app first, then restart the session |
| External screen goes black after a few minutes | XFCE's screensaver. Move the mouse, or raise `/saver/idle-activation/delay` in the `xfce4-screensaver` xfconf channel |
| Phone's own cursor appears | Mouse capture was lost. Tap the xdesx touch screen |
| No sound | Check the output in the top bar. Many monitors have no speakers |
| Ctrl + letter does nothing on the soft keyboard | Pinyin mode keeps the letter in the IME. Switch to the English layout or use a physical keyboard |
| Chinese with a physical keyboard in Linux | Start your own input method in the session (for example fcitx5 in Termux, with its environment and config); the phone's input method through xdesx's text channel always works too |
| Android apps get no input on Xiaomi | Turn on **USB debugging (Security settings)** in Developer options |
| Flickering blocks in GPU programs on the car | Turnip's tiled rendering is interrupted by the composition of Android Auto's display. Start them with `TU_DEBUG=sysmem`; for Chromium, `--use-angle=gl --disable-features=Vulkan` is also faster |

## Limitations

- xdesx is tested mainly on one phone (the European Xiaomi 15 Ultra) and the Mac app on one M4 Mac; other phones may behave differently, and proot and chroot environments are little tested
- Android apps need activation through wireless debugging or Shizuku, and only one full screen app or desktop can use the display at a time. Split screen, several windows and multiple displays come later (phase 2), as do Windows support and receiver protocol v3
- Mac sound plays without lip sync
- Mac Screen Sharing — the Mac's own desktop, nothing installed on the Mac — allows one connection per Mac and takes about ten seconds to the first picture, and any network change ends it ([the Mac section](#the-macs-own-desktop-with-nothing-installed-there))
- Android Auto: only while parked. When Android Auto closes xdesx or disconnects, the desktop keeps running without its window, and Android apps keep running and come back when xdesx is opened on the car again. DRM video (some streaming apps) may be black on the car. Android apps on the car need activation, as on an external display, and go back to the phone when the session ends
- Termux and xdesx must both stay alive. Aggressive system cleaners can kill them
- Wireless display: one phone per receiver, picture and sound only, and only as smooth as the Wi-Fi. Tested with a 32-bit Android 9 projector
- Used daily on a single phone, the European Xiaomi 15 Ultra, and barely tested on others
- The Mac app is for Apple silicon and tested on one M4 Mac. It is self-signed, and over Wi-Fi it is not encrypted, like the other wireless modes. There is no Windows or Linux version yet

## Building

The default branch is `xdesx`, `master` tracks upstream. Pushes build on GitHub Actions, and tags like `v0.2.0` publish a release, signed with the key in the repository secrets (see `.github/workflows/release.yml`). A tag with a suffix, such as `v0.6.0-beta.1`, publishes a pre-release.

```sh
git clone --recursive https://github.com/n2ray/xdesx
cd xdesx && ./gradlew assembleDebug      # needs the Android SDK and NDK
```

To merge upstream:

```sh
git remote add upstream https://github.com/termux/termux-x11
git fetch upstream && git merge upstream/master
```

The Mac app is in `desktop/`, written in Rust. On a Mac with Rust and Homebrew's `sdl2`, run `cargo build --release` in that directory. `desktop/packaging/build-app.sh` makes the package.

xdesx relies on upstream's manifest, class names under `com.termux.x11` and the `LorieView` API. The app id is set in `lorie-app/build.gradle` and `shell-loader/build.gradle`, and they must match.

## Built by me and an AI

I built xdesx together with an AI, test it on the devices I have, and use it every day.

If xdesx is useful to you, you can [buy me a coffee on Ko-fi](https://ko-fi.com/n2ray).

## License

GPL-3.0, same as Termux:X11. All credit for the X server and rendering goes to the [Termux:X11 authors](https://github.com/termux/termux-x11).

The Mac client (Mac windows and the Mac desktop on the external screen) talks to [Sill](https://github.com/Saffsanity/sill) by Noah Saffer and reuses code from [Sall](https://github.com/n2ray/sall), a third-party Android client for Sill that I (n2ray) also wrote. Neither is an official Sill app. The code is used under the Apache License 2.0 (`LICENSES/Apache-2.0-Sill.txt`, `NOTICE-Sill.txt` in the app).

The touchpad's two-finger scroll and pinch rules and its scroll axis lock are ported from [libinput](https://gitlab.freedesktop.org/libinput/libinput) (MIT, `LICENSES/MIT-libinput.txt`). GPU drawing in the X server (glamor) comes from [termux_on_dex](https://github.com/PietroCav501/termux_on_dex) by PietroCav501 (GPL-3.0).
