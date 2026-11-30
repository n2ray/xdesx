# xdesx

[简体中文](README.zh-CN.md)

An external-display-first desktop for Android. Open Android apps, Ubuntu apps and Mac Screen Sharing side by side on a connected monitor. Use a mouse and keyboard, or use the phone as a touchpad. xdesx and the phone-first XDesk app can be installed together.

Install **xdesx.apk** on its own. XDesk and Termux are not required. Download the optional Ubuntu core in Global Settings only when you want to run Linux apps.

**[Download the latest xdesx (Android APK)](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)** · [Setup and release notes](https://github.com/n2ray/xdesx/releases/latest)

xdesx 的桌面和开始菜单都在外接显示器上。安卓应用、Ubuntu 应用和 Mac 共享桌面可以各占一个窗口，手机可以当触摸板。支持 Android 11 或更高版本的 ARM64 手机。可使用手机内屏，或连接兼容的无线接收器；使用有线外屏时，手机需支持视频输出。只装 **xdesx.apk** 就能启动外屏桌面，无需先安装 XDesk 或 Termux。用到 Linux 应用时，再到全局设置下载 Ubuntu 核心。

This repository hosts xdesx source, issues, signed builds and releases. XDesk and xdesx share Git history, so fixes to common components can be cherry-picked between the projects. [Source for 0.1.0](https://github.com/n2ray/xdesx/tree/54a79b2e2e5e883fd32af9eae0d05de39b28b940) · [XDesk](https://github.com/n2ray/xdesk)

[Known issues and workarounds · 已知问题与解决办法](COMPATIBILITY.md)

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

Unplug the monitor and keep working on the phone. Plug it back in and the same desktop and its open windows move back to the monitor.

Android apps and Mac Screen Sharing can also switch from a desktop window to native fullscreen on the external display. Linux apps use X11 fullscreen.

## Chinese input / 中文输入

For a physical keyboard, we recommend **Fcitx5 for Android (小企鹅输入法)** based on tests with a Xiaomi phone, HDMI and a Logitech K380s on preview.12. In Fcitx5's candidate window settings, choose the system default. Clicking the address bar in windowed Android Chrome then kept the full keyboard hidden, and typing Pinyin showed candidates on the monitor. Without a physical keyboard, open **Desktop Controls → Phone keyboard**, then click the external text field and type on the phone. xdesx leaves this Fcitx5 preference under your control.

**实体键盘**：推荐小企鹅输入法。在小企鹅设置中打开「候选窗口 → 显示候选窗口 → 系统默认」。小米接 HDMI 和 K380s 实测，鼠标点外屏安卓 Chrome 地址栏时，完整软键盘保持收起；打拼音后，外屏显示候选词。这个选项也影响手机，由你自行选择。

**手机键盘**：未接实体键盘时，从「桌面控制 → 手机键盘」启用，再点外屏输入框。在手机上打拼音、点选「你好」，文字会进入外屏安卓 Chrome。

**Ubuntu 应用**：已验证 Chrome 地址栏及网页输入框的候选框跟随文字光标。xfce4-terminal 第一次冷启动偶尔需要重新打开。Blender 这类未提供文字光标位置的应用会回退到最后用实体鼠标点击输入框的位置。以上是 preview.12 的测试结果，其他输入法或机型的表现可能不同。
