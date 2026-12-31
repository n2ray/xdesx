# xdesx

**Your phone is the computer.**

Turn your Android phone into a desktop workstation with real Ubuntu software, native Android apps, and a window into your Mac. Everything comes together in one desktop, without rooting your phone.

[Website](https://xdesx.app/en/) · [Download APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [Wireless receiver](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) · [简体中文](README.zh-CN.md)

![Android and Ubuntu apps side by side on the xdesx desktop](docs/img/xdesx-desktop.png)

## What makes xdesx different?

- **Real Linux, running on your phone.** Install desktop browsers, office software and development tools with APT in the built-in ARM64 Ubuntu environment. [Burrow](https://github.com/n2ray/burrow) runs Linux applications directly on Android's kernel, without a VM or ptrace-based PRoot.
- **Hardware-accelerated graphics and media.** OpenGL and Vulkan acceleration on compatible Adreno GPUs, with Mesa Turnip and optional Qualcomm vendor drivers. Linux apps can use hardware video decoding and the phone's camera and microphone.
- **Android + Ubuntu + Mac, side by side.** Native Android apps, Linux windows and your Mac's High Performance Screen Sharing in a single workspace. Mac apps run on your Mac; its display, audio and input travel over your local network. No Mac companion app needed.
- **A desktop that goes anywhere.** Use the phone's screen, USB-C/HDMI, an Android wireless receiver, or a browser on your iPad or computer. Keep working when you unplug the monitor. Touch, trackpad and keyboard/mouse input, native Android widgets and adaptive refresh on supported 120 Hz phone displays.
- **Give AI agents access to Android.** An optional open platform lets your own agents or scripts operate allowlisted Android apps on a hidden, muted screen. Run the agent on the phone or connect over SSH; take over the app when needed. [Agent guide](MANUAL.md#6-let-an-agent-work-android-apps) · [xdesx Skill](skills/xdesx/SKILL.md)

## Get started

**ARM64 · Android 11+ · No root**

1. [Install xdesx](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) and activate it with wireless debugging or Shizuku.
2. Connect a display or choose **More → Use desktop on phone**.
3. In the **X** menu, open Settings and install Ubuntu when you need Linux apps.

Hardware acceleration and wired display support depend on your device. Mac sharing requires Apple silicon and macOS 14+ with High Performance Screen Sharing. The open platform requires Android 14+, Ubuntu and wireless-debugging activation.

[User manual](MANUAL.md) · [Release notes](https://github.com/n2ray/xdesx/releases/latest) · [Compatibility](COMPATIBILITY.md) · [Documentation](docs/README.md)

**Security:** Install only trusted software and agents. Linux apps share one Android UID; some browser sandboxes are disabled. Wireless display streams are unencrypted. Back up files before resetting Ubuntu. [Security and privacy](docs/security.md)

## Open source

xdesx shares its origins with [XDesk](https://github.com/n2ray/xdesk) and is released independently. Built with contributions from the open-source ecosystem: Termux:X11, Termux Packages, X.Org, Xfce, Ubuntu, Debian, Mesa, Arm Vulkan WSI Layer, libhybris, termux-va, PipeWire, AOSP, Shizuku, libadb-android, scrcpy and libinput. Mac sharing uses control message formats from rootshell-vnc (MIT); see [provenance](docs/mac-share-provenance.md).

[GPL-3.0-only](LICENSE) · [Third-party notices](lorie-app/src/main/assets/licenses) · [Report an issue](https://github.com/n2ray/xdesx/issues)
