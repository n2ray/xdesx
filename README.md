# xdesx

Open Android apps, Ubuntu apps and a shared Mac desktop side by side on a monitor, all from your Android phone. Use a keyboard and mouse, or use the phone as a touchpad and keyboard.

**[Download APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)** · [Release notes](https://github.com/n2ray/xdesx/releases/latest) · [简体中文](README.zh-CN.md)

## Getting started

Install **xdesx.apk** on an ARM64 phone running Android 11 or later. The APK includes the desktop and runs independently of XDesk and Termux. Wired monitors require a phone with video output. You can also use the phone screen or a compatible wireless receiver.

To run Linux apps, download the optional Ubuntu core from **Global Settings → Linux**.

On Xiaomi phones with HyperOS, add xdesx to **Game Turbo** (游戏加速). Otherwise HyperOS caps the CPU clock for xdesx and its Linux apps, and video playback stutters. Other brands may have a similar game mode.

## Phone desktop in 1.0.0

Text is larger and sharper: new UI sizes up to 300%, a choice of upscaler (Sharp, FSR) below native render, the phone's own UI font, HiDPI icons for GTK programs and an optional small-text font. Mac Screen Sharing keeps its proportions in portrait and recovers after a long absence. Ubuntu's sound no longer clicks.

Use the desktop on the phone at its full refresh rate or move it to an external display, in portrait or landscape. Every screen remembers its own render resolution, UI size, frame rate limit (Auto / 30 / 60 / 120) and window positions. Mac Screen Sharing and Android apps fullscreen follow the size of the current screen. When nobody sees the desktop, Linux apps slow to 5 frames per second and keep running. Ubuntu's sound runs on PipeWire, and the phone's microphone and cameras work in Linux programs such as browsers and video calls. A new Ubuntu installs with everything it needs and opens programs at once. [1.0.0 release notes](release-notes/xdesx-1.0.0.md)

## Ubuntu graphics and video

Ubuntu uses Mesa Turnip by default. On supported Snapdragon devices, run the rendering test under **Global Settings → Linux** to enable the Qualcomm Vulkan driver. Save your work before restarting Ubuntu to apply the change.

In a Qualcomm session, you can run one program with Turnip without restarting Ubuntu. For example, fully quit Firefox, then run `xdesx-gpu-run turnip firefox` in the desktop terminal. An existing process keeps its original driver. Other programs still use the session default.

Version 1.0 focuses on browsing in Chrome and Firefox, hardware video decoding, and reliable windows, input and audio. Steam and game compatibility will be tested separately after 1.0.

**Downloads** · [xdesx 1.0.0 APK](https://github.com/n2ray/xdesx/releases/download/v1.0.0/xdesx.apk) · [Ubuntu core r2](https://github.com/n2ray/xdesx/releases/download/xdesx-ubuntu-apps-r2/xdesx-ubuntu-apps-arm64.tar.gz)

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
