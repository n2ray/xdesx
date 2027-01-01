# xdesx

**Oh look, yet another Android desktop app.**

Clearly, the world was running short of those.

I wanted Android apps, Linux apps and my Mac desktop in the same workspace, so I wrote a windowed desktop for Android. xdesx has its own desktop interface, built-in ARM64 Ubuntu for the Linux apps, and a client for Mac High Performance Screen Sharing. No root required.

[Website](https://xdesx.app/en/) · [Download APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [Wireless receiver](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) · [简体中文](README.zh-CN.md)

![Android and Ubuntu apps side by side on the xdesx desktop](docs/img/xdesx-desktop.png)

## So, what's in this thing?

- There's an actual Ubuntu environment in there. [Burrow](https://github.com/n2ray/burrow) runs ARM64 Linux programs on Android's kernel, without a VM or ptrace-based PRoot. Install browsers, office software or development tools with APT; they open right alongside your native Android apps.
- The GPU was already in the phone, so why not use it? Compatible Adreno devices get OpenGL and Vulkan acceleration via Mesa Turnip or optional Qualcomm vendor drivers, plus hardware video decoding and access to the phone's camera and microphone. You can [pick a graphics driver per app or game](profiles/README.md).
- And yes, Steam. The ARM64 client runs locally, with FEX and optional Proton for compatible PC games. [Some games I've tried](docs/steam.md).
- The Mac is still a Mac. High Performance Screen Sharing brings its desktop and sound into xdesx over the local network, with keyboard and mouse control going back to the Mac. No Mac companion app needed.
- A monitor is optional. Use the phone's screen, USB-C/HDMI, an Android wireless receiver, or a browser on your iPad or computer. Unplug the monitor and carry on. Touch, trackpad, keyboard and mouse, Android widgets, and adaptive refresh on supported 120 Hz phone displays are all part of it.
- Even your AI agent gets its own screen. Give it access to the Android apps you allow, locally or over SSH. It works on a hidden, muted screen while you keep using the phone. Take over the app yourself, or have the agent hand the app or a finished Linux file over to your desktop.

## Getting it running

**ARM64 · Android 11+ · No root**

1. [Install xdesx](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) and activate it with wireless debugging or Shizuku.
2. Connect a display or choose **More → Use desktop on phone**.
3. In the **X** menu, open Settings and install Ubuntu.

### Let your agent have a go

Enable the Open Platform and allow the apps you want your agent to use. On the machine running your agent (Node.js 22.20+):

~~~sh
npx skills add n2ray/xdesx -g
~~~

Run xdesx commands as the Ubuntu user `xdesk`, not root. [Agent setup](MANUAL.md#6-let-an-agent-work-android-apps) · [Skill](skills/xdesx/SKILL.md)

### Yes, Steam too

In a Linux terminal within xdesx as `xdesk` (not root), review the [installer](linux/steam/install-steam.sh) and run:

~~~sh
curl -fsSL https://raw.githubusercontent.com/n2ray/xdesx/main/linux/steam/install-steam.sh | sh -s -- --proton
~~~

Launch **Steam (xdesx)** from the menu or run `xdesx-steam`. Omit `--proton` if you only want the Steam client. [Setup and game compatibility](docs/steam.md)

A few caveats: hardware acceleration, wired displays and game compatibility depend on your device. Mac sharing requires Apple silicon and macOS 14+ with High Performance Screen Sharing. The Open Platform requires Android 14+, Ubuntu and wireless-debugging activation.

[User manual](MANUAL.md) · [Release notes](https://github.com/n2ray/xdesx/releases/latest) · [Compatibility](COMPATIBILITY.md) · [Documentation](docs/README.md)

**Security:** Install only trusted software and agents. Linux apps share one Android UID; some browser sandboxes are disabled. Wireless display streams are unencrypted. Back up files before resetting Ubuntu. [Security and privacy](docs/security.md)

## Credit where it's due

xdesx shares its origins with [XDesk](https://github.com/n2ray/xdesk) and is released independently. Built with contributions from the open-source ecosystem: Termux:X11, Termux Packages, X.Org, Xfce, Ubuntu, Debian, Mesa, Arm Vulkan WSI Layer, libhybris, termux-va, PipeWire, AOSP, Shizuku, libadb-android, scrcpy and libinput. Mac sharing uses control message formats from rootshell-vnc (MIT); see [provenance](docs/mac-share-provenance.md).

[GPL-3.0-only](LICENSE) · [Third-party notices](lorie-app/src/main/assets/licenses) · [Report an issue](https://github.com/n2ray/xdesx/issues)

