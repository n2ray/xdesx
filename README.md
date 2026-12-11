# xdesx

Open Android apps, Ubuntu apps and a shared Mac desktop side by side on a monitor, all from your Android phone. Use a keyboard and mouse, or use the phone as a touchpad and keyboard.

**[Download APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)** · [Release notes](https://github.com/n2ray/xdesx/releases/latest) · [简体中文](README.zh-CN.md)

## Getting started

Install **xdesx.apk** on an ARM64 phone running Android 11 or later. The APK includes the desktop and runs independently of XDesk and Termux. Wired monitors require a phone with video output. You can also use the phone screen or a compatible wireless receiver.

To run Linux apps, download the optional Ubuntu core from **Global Settings → Linux**.

## Phone desktop in 1.0.0

Every program decodes video in hardware, the phone's cameras are ordinary webcams, sound runs about 30 ms behind, the clipboard carries images and large text, and a Mac's desktop takes the phone's own gestures. Steam and WeChat run, Ubuntu programs find the GPU by themselves, and the desktop no longer starts or stops behind your back.

Use the desktop on the phone at its full refresh rate or move it to an external display, in portrait or landscape. Every screen remembers its own render resolution, UI size, frame rate limit (Auto / 30 / 60 / 120) and window positions. Mac Screen Sharing and Android apps fullscreen follow the size of the current screen. When nobody sees the desktop, Linux apps slow to 5 frames per second and keep running. Ubuntu's sound runs on PipeWire, and the phone's microphone and cameras work in Linux programs such as browsers and video calls. A new Ubuntu installs with everything it needs and opens programs at once. [1.0.0 release notes](release-notes/xdesx-1.0.0.md)

## Ubuntu graphics and games

Ubuntu defaults to Mesa Turnip. On supported Snapdragon devices, test the Qualcomm Vulkan driver under **Global Settings → Linux** to unlock it. The rendering test has passed on the Xiaomi 15 Ultra (Adreno 830). Compatibility Profiles can still select Turnip for an individual game.

Import a tested profile by desktop ID or Steam AppID, review its device and dependency notes, or export your own TOML to Downloads. Steam and game compatibility tools are optional installs inside Ubuntu. [Browse profiles](profiles/) · [Steam setup and tested games](docs/steam.md#english)

## Install Steam and DroidDeck-Proton

1. Install Ubuntu from **Global Settings → Linux**, then open a terminal **inside the xdesx Ubuntu desktop** as the regular desktop user. The r2 image supplies the ARM64 environment.
2. Extract the FEX image for x86 libraries and make it available at `/usr/share/guestos/fex-mesa`. Install Valve’s ARM64 Steam client in `~/.local/share/Steam`, then launch it from that desktop and let it update. [Copyable installation commands](docs/steam.md#install)
3. If you want DroidDeck-Proton, exit Steam, verify the ARM64 tarball with its SHA-512 file, and extract it directly into `~/.local/share/Steam/compatibilitytools.d/`. The archive creates its own folder. Restart Steam and choose **Library → game → Properties → Compatibility → Force the use of a specific Steam Play compatibility tool → DroidDeck-Proton 11-14.2**. Steam’s ARM64 Proton Experimental is also an option.

**Downloads** · [xdesx 1.0.0 APK](https://github.com/n2ray/xdesx/releases/download/v1.0.0/xdesx.apk) · [Ubuntu core r2](https://github.com/n2ray/xdesx/releases/download/xdesx-ubuntu-apps-r2/xdesx-ubuntu-apps-arm64.tar.gz) · [Steam ARM64 ZIP](https://client-update.steamstatic.com/bins_linuxarm64_linuxarm64.zip.c13c3c67a90a36b03e371fa4604e85c799513b69) · [FEX Ubuntu 24.04 SquashFS](https://rootfs.fex-emu.gg/Ubuntu_24_04/2026-08-11/Ubuntu_24_04.sqsh) · [DroidDeck-Proton 11-14.2 ARM64](https://github.com/Droid-Deck/DroidDeck-Proton/releases/download/DroidDeck-Proton-11-14.2/DroidDeck-Proton-11-14.2-aarch64.tar.gz) · [SHA-512](https://github.com/Droid-Deck/DroidDeck-Proton/releases/download/DroidDeck-Proton-11-14.2/DroidDeck-Proton-11-14.2-aarch64.sha512sum)

## Desktop architecture

```text
                     xdesx on Android
                            |
        +-------------------+-------------------+
        |                   |                   |
   Android apps         Linux apps          Mac desktop
   run on phone       run in Ubuntu        runs on Mac
        |               (Burrow)                |
   Android virtual          |            Screen Sharing
      displays              |                   |
        |                   |                   |
        +-------------------+-------------------+
                            |
                 Built-in X11 desktop
                 xfwm4  |  XFCE panel
                            |
        +-------------------+-------------------+
        |                   |                   |
   Phone screen        USB-C / HDMI       xdesk receiver
                                            (wireless)
```

Unplug the monitor and keep working on the phone. Reconnect it and the same desktop and its open windows move back to the monitor.

Android apps and Mac Screen Sharing can switch to native fullscreen on the monitor. Linux apps use X11 fullscreen.

<details>
<summary>Chinese input</summary>

For Pinyin with a physical keyboard, we recommend Fcitx5 for Android. Set its candidate window to **System default**. On a Xiaomi phone with HDMI and a Logitech K380s, candidates appeared on the monitor in Android Chrome and followed the caret in Ubuntu Chrome. Without a physical keyboard, choose **Desktop Controls → Phone keyboard**, then click the text field.

</details>

## Sister project and feedback

**xdesx** starts on the monitor. Open apps from its launcher and arrange their windows there. **XDesk** starts on the phone. Pick an app or session on the phone and choose where to display it. The projects share roots, release independently and can be installed together. [Explore XDesk](https://github.com/n2ray/xdesk)

We’d love to hear how xdesx works on your setup. When reporting a problem, include your phone model, Android version and how you connected the display. [Known issues](COMPATIBILITY.md) · [Share feedback](https://github.com/n2ray/xdesx/issues)

## License and credits

xdesx is distributed under the [GNU General Public License v3](LICENSE). Third-party components retain their own licenses and copyright notices. [Bundled notices](lorie-app/src/main/assets/licenses)

Thanks to the people behind the projects that make this desktop possible:

- **Desktop and windows:** XDesk, Termux:X11, Termux Packages, X.Org and Xfce (xfwm4 and xfce4-panel).
- **Linux apps and graphics:** Burrow, Ubuntu, Debian, Mesa and termux-va.
- **Android and input:** AOSP, Shizuku, libadb-android, scrcpy and libinput.
- **Mac Screen Sharing:** the protocol and input work owes rootshell-vnc (MIT) its control records and pointer/key formats; the SRTP and the capability resources are ours. [What came from where](docs/mac-share-provenance.md)

For the credits shipped with your build, open **Global Settings → About & Diagnostics → Open-source credits**.
