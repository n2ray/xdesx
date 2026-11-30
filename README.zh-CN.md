# xdesx

[English](README.md)

xdesx 的桌面和开始菜单都在外接显示器上。安卓应用、Ubuntu 应用和 Mac 共享桌面可以各占一个窗口，手机可以当触摸板。支持 Android 11 或更高版本的 ARM64 手机。可使用手机内屏，或连接兼容的无线接收器；使用有线外屏时，手机需支持视频输出。只装 **xdesx.apk** 就能启动外屏桌面，无需先安装 XDesk 或 Termux。用到 Linux 应用时，再到全局设置下载 Ubuntu 核心。

[下载最新版 APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [发布说明](https://github.com/n2ray/xdesx/releases/latest) · [已知问题与解决办法](COMPATIBILITY.md)

## 桌面架构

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

拔掉显示器后，可以在手机上继续工作。重新接上显示器，同一个桌面会连同已打开的窗口一起移回外屏。

安卓应用和 Mac 共享桌面可以从窗口切换到外屏原生全屏。Linux 应用使用 X11 全屏。

本仓库维护 xdesx 的源码、问题反馈和正式版本。xdesx 可以与以手机为中心的 [XDesk](https://github.com/n2ray/xdesk) 同时安装。

## 中文输入

**实体键盘**：推荐小企鹅输入法。在小企鹅设置中打开「候选窗口 → 显示候选窗口 → 系统默认」。小米接 HDMI 和 K380s 实测，鼠标点外屏安卓 Chrome 地址栏时，完整软键盘保持收起；打拼音后，外屏显示候选词。这个选项也影响手机，由你自行选择。

**手机键盘**：未接实体键盘时，从「桌面控制 → 手机键盘」启用，再点外屏输入框。在手机上打拼音、点选「你好」，文字会进入外屏安卓 Chrome。

**Ubuntu 应用**：已验证 Chrome 地址栏及网页输入框的候选框跟随文字光标。xfce4-terminal 第一次冷启动偶尔需要重新打开。Blender 这类未提供文字光标位置的应用会回退到最后用实体鼠标点击输入框的位置。以上是 preview.12 的测试结果，其他输入法或机型的表现可能不同。
