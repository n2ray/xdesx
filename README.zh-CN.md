# xdesx

把安卓手机接上显示器，就能在同一个桌面并排使用安卓应用、Ubuntu 应用和 Mac 共享桌面。可以接键盘和鼠标，也可以直接用手机当触摸板和键盘。

**[下载 APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)** · [发布说明](https://github.com/n2ray/xdesx/releases/latest) · [English](README.md)

## 开始使用

在运行 Android 11 或更高版本的 ARM64 手机上安装 **xdesx.apk** 即可，桌面已内置，无需另装 XDesk 或 Termux。有线连接需要手机支持视频输出，也可以直接使用手机内屏或兼容的无线接收器。

想运行 Linux 应用时，再到 **全局设置 → Linux** 下载 Ubuntu 核心。

使用 HyperOS 的小米手机，请把 xdesx 加进**游戏加速**。否则 HyperOS 会限制 xdesx 和其中 Linux 应用的 CPU 频率，视频和游戏会卡顿。其他品牌可能也有类似的游戏模式。

## 0.3.7 的手机桌面

文字更大、更清楚：界面大小最高 300%，渲染低于原生时可选清晰或 FSR 放大，使用手机自己的界面字体，GTK 程序在高分屏下绘制 2 倍图标，还可下载小字优化字体。Mac 共享桌面竖屏比例正确，长时间离开后能自动恢复画面。Ubuntu 的声音不再有爆音。

桌面可以在内屏按屏幕最高刷新率使用，也可以移到外屏，横竖屏都行。每块屏幕各自记住渲染分辨率、界面大小、帧率上限（自动 / 30 / 60 / 120）和窗口位置。Mac 共享桌面和安卓应用全屏都跟随当前屏幕的大小。桌面不可见时，Linux 应用降到每秒 5 帧并继续运行。Ubuntu 的声音改用 PipeWire，手机话筒和摄像头可以在浏览器、视频会议等 Linux 程序中使用。新装的 Ubuntu 一次装齐所需组件，程序马上就能打开。[0.3.7 发布说明](release-notes/xdesx-0.3.7.md)

## Ubuntu 图形与游戏

Ubuntu 默认使用 Mesa Turnip。支持的骁龙设备可在**全局设置 → Linux** 运行渲染测试，通过后可选择高通原厂 Vulkan 驱动。小米 15 Ultra（Adreno 830）已通过实测。「应用兼容性配置」仍可单独为游戏选择 Turnip。

配置按桌面应用 ID 或 Steam AppID 匹配。别人实测后给的配置文件从手机下载目录导入，导入前先看应用 ID、备注和它需要什么；也可以把自己的 TOML 导出到下载目录分享。Steam 和游戏兼容工具按需在 Ubuntu 里安装。[怎么编写配置](profiles/README.md) · [Steam 安装与游戏实测](docs/steam.md#中文)

## 安装 Steam 和 DroidDeck-Proton

1. 在 **全局设置 → Linux** 安装 Ubuntu，然后以普通桌面用户打开 **xdesx 的 Ubuntu 桌面终端**。r2 核心提供 ARM64 环境。
2. 解压提供 x86 运行库的 FEX 镜像，让 `/usr/share/guestos/fex-mesa` 指向它。把 Valve 的 ARM64 Steam 客户端装进 `~/.local/share/Steam`，从桌面终端启动，等它更新后登录。[可复制的分步安装命令](docs/steam.md#install)
3. 如需 DroidDeck-Proton，先从 Steam 菜单彻底退出客户端，用 SHA-512 文件校验 ARM64 压缩包，再直接解压到 `~/.local/share/Steam/compatibilitytools.d/`。压缩包会自己创建子目录。重新打开 Steam，在 **库 → 游戏 → 属性 → 兼容性** 勾选「强制使用特定 Steam Play 兼容性工具」，选择 **DroidDeck-Proton 11-14.2**。也可以选 Steam 自带的 ARM64 Proton Experimental。

**文件下载** · [xdesx 0.3.7 APK](https://github.com/n2ray/xdesx/releases/download/v0.3.7/xdesx.apk) · [Ubuntu core r2](https://github.com/n2ray/xdesx/releases/download/xdesx-ubuntu-apps-r2/xdesx-ubuntu-apps-arm64.tar.gz) · [Steam ARM64 ZIP](https://client-update.steamstatic.com/bins_linuxarm64_linuxarm64.zip.c13c3c67a90a36b03e371fa4604e85c799513b69) · [FEX Ubuntu 24.04 SquashFS](https://rootfs.fex-emu.gg/Ubuntu_24_04/2026-08-11/Ubuntu_24_04.sqsh) · [DroidDeck-Proton 11-14.2 ARM64](https://github.com/Droid-Deck/DroidDeck-Proton/releases/download/DroidDeck-Proton-11-14.2/DroidDeck-Proton-11-14.2-aarch64.tar.gz) · [SHA-512](https://github.com/Droid-Deck/DroidDeck-Proton/releases/download/DroidDeck-Proton-11-14.2/DroidDeck-Proton-11-14.2-aarch64.sha512sum)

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
