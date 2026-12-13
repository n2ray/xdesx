# xdesx

把安卓手机接上显示器，就能在同一个桌面并排使用安卓应用、Ubuntu 应用和 Mac 共享桌面。可以接键盘和鼠标，也可以直接用手机当触摸板和键盘。

**[下载 APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)** · [发布说明](https://github.com/n2ray/xdesx/releases/latest) · [English](README.md)

## 开始使用

在运行 Android 11 或更高版本的 ARM64 手机上安装 **xdesx.apk** 即可，桌面已内置，无需另装 XDesk 或 Termux。有线连接需要手机支持视频输出，也可以直接使用手机内屏或兼容的无线接收器。

想运行 Linux 应用时，再到 **全局设置 → Linux** 下载 Ubuntu 核心。

使用 HyperOS 的小米手机，请把 xdesx 加进**游戏加速**。否则 HyperOS 会限制 xdesx 和其中 Linux 应用的 CPU 频率，视频播放会卡顿。其他品牌可能也有类似的游戏模式。

## 1.0.0 的手机桌面

文字更大、更清楚：界面大小最高 300%，渲染低于原生时可选清晰或 FSR 放大，使用手机自己的界面字体，GTK 程序在高分屏下绘制 2 倍图标，还可下载小字优化字体。Mac 共享桌面竖屏比例正确，长时间离开后能自动恢复画面。Ubuntu 的声音不再有爆音。

桌面可以在内屏按屏幕最高刷新率使用，也可以移到外屏，横竖屏都行。每块屏幕各自记住渲染分辨率、界面大小、帧率上限（自动 / 30 / 60 / 120）和窗口位置。Mac 共享桌面和安卓应用全屏都跟随当前屏幕的大小。桌面不可见时，Linux 应用降到每秒 5 帧并继续运行。Ubuntu 的声音改用 PipeWire，手机话筒和摄像头可以在浏览器、视频会议等 Linux 程序中使用。新装的 Ubuntu 一次装齐所需组件，程序马上就能打开。[1.0.0 发布说明](release-notes/xdesx-1.0.0.md)

## Ubuntu 图形与视频

Ubuntu 默认使用 Mesa Turnip。在支持的骁龙设备上，可在**全局设置 → Linux** 运行渲染测试，通过后可切换到高通原厂 Vulkan 驱动。切换前请先保存工作，重启 Ubuntu 后生效。

在高通原厂会话里，可以让单个程序使用 Turnip，无需重启 Ubuntu。例如，先完全退出 Firefox，再在桌面终端运行 `xdesx-gpu-run turnip firefox`。已运行的进程会沿用原驱动，其他程序仍使用会话默认驱动。

1.0 优先保障 Chrome 和 Firefox 的日常浏览、视频硬件解码，以及桌面窗口、输入和音频的稳定性。Steam 与游戏兼容性将在 1.0 后单独验证。

**文件下载** · [xdesx 1.0.0 APK](https://github.com/n2ray/xdesx/releases/download/v1.0.0/xdesx.apk) · [Ubuntu core r2](https://github.com/n2ray/xdesx/releases/download/xdesx-ubuntu-apps-r2/xdesx-ubuntu-apps-arm64.tar.gz)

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

安卓应用和 Mac 共享桌面可以切换到外屏原生全屏。Linux 应用使用 X11 全屏。

<details>
<summary>中文输入</summary>

用实体键盘打拼音，推荐小企鹅输入法。在小企鹅设置里选择「候选窗口 → 显示候选窗口 → 系统默认」。用小米手机、HDMI 和罗技 K380s 实测，安卓 Chrome 的候选框显示在外屏，Ubuntu Chrome 的候选框跟随文字光标。没有实体键盘时，从「桌面控制 → 手机键盘」启用输入，再点目标输入框。

</details>

## 同根项目与反馈

**xdesx 尝试以外屏为中心**，从显示器上的开始菜单打开应用，在桌面上排列窗口。**XDesk 尝试以手机为中心**，先在手机上选好应用或会话，再决定送到哪块屏幕。两个项目同根，各自发版，可以装在同一台手机上。[了解 XDesk](https://github.com/n2ray/xdesk)

欢迎用自己的设备试试，也欢迎分享好用的地方和遇到的问题。反馈问题时，带上手机型号、Android 版本和显示器连接方式，会更方便定位。[已知问题](COMPATIBILITY.md) · [提交反馈](https://github.com/n2ray/xdesx/issues)

## 许可证与致谢

xdesx 采用 [GNU 通用公共许可证第 3 版（GPLv3）](LICENSE)。第三方组件保留各自的许可证和版权声明。[随 APK 提供的许可声明](lorie-app/src/main/assets/licenses)

感谢以下项目的开发者和维护者：

- **桌面与窗口**：XDesk、Termux:X11、Termux Packages、X.Org，以及 Xfce 的 xfwm4 和 xfce4-panel。
- **Linux 应用与图形**：Burrow、Ubuntu、Debian、Mesa 和 termux-va。
- **安卓与输入**：AOSP、Shizuku、libadb-android、scrcpy 和 libinput。
- **Mac 共享桌面**：控制记录和键鼠消息的格式来自 rootshell-vnc（MIT），SRTP 与能力资源是自己按 RFC 和实测重建的。[哪些东西来自哪里](docs/mac-share-provenance.md)

在「全局设置 → 关于与诊断 → 开源项目致谢」中可以查看当前安装版本随附的项目名单。
