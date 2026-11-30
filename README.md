# xdesx

Open Android apps, Ubuntu apps and a shared Mac desktop side by side on a monitor, all from your Android phone. Use a keyboard and mouse, or use the phone as a touchpad and keyboard.

**[Download APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)** · [Release notes](https://github.com/n2ray/xdesx/releases/latest) · [简体中文](README.zh-CN.md)

## Getting started

Install **xdesx.apk** on an ARM64 phone running Android 11 or later. The APK includes the desktop and runs independently of XDesk and Termux. Wired monitors require a phone with video output. You can also use the phone screen or a compatible wireless receiver.

To run Linux apps, download the optional Ubuntu core from **Global Settings → Linux**.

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
