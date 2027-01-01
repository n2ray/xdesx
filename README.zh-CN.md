# xdesx

**好吧，又双叒叕一个 Android 桌面 App。**

毕竟世界上这种 App 实在是太少了。

我想在同一个桌面上并排使用 Android 和 Linux 应用，需要时还能把 Mac 桌面接进来，于是自己写了一个。xdesx 有自己的窗口化桌面，内置 ARM64 Ubuntu 用来运行 Linux 应用，Mac 则通过高性能屏幕共享接入。无需 Root。

[官网](https://xdesx.app/) · [下载 APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [无线接收端](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) · [English](README.md)

![xdesx 桌面中的 Android 和 Ubuntu 应用并排运行](docs/img/xdesx-desktop.zh-CN.png)

## 最后折腾出了点什么？

- 里面装了一套真正的 Ubuntu。[Burrow](https://github.com/n2ray/burrow) 让 ARM64 Linux 程序直接使用 Android 内核，不需要虚拟机，也不需要基于 ptrace 的 PRoot。用 APT 安装浏览器、办公软件或开发工具，它们可以和 Android 原生应用并排打开。
- 手机里的 GPU 总不能闲着吧。兼容的 Adreno 设备支持 Mesa Turnip 或高通原厂驱动的 OpenGL、Vulkan 加速，以及硬件视频解码、摄像头和麦克风。还可以给不同应用或游戏[单独选驱动](profiles/README.md)。
- 没错，还有 Steam。ARM64 Steam 客户端在手机本地运行，借助 FEX 和可选的 Proton 运行兼容的 PC 游戏。[我实测过的一些游戏](docs/steam.md)。
- Mac 还是那台 Mac。通过局域网高性能屏幕共享，把 Mac 桌面的画面和声音接入 xdesx，键鼠操作则传回 Mac。不需要在 Mac 上安装专用客户端。
- 不一定非要接显示器。手机内屏、USB-C/HDMI 外屏、Android 无线接收端，或者 iPad、电脑上的浏览器都可以用。拔掉外屏继续工作，支持触摸、触摸板、键鼠、Android 原生小组件和兼容主屏的 120 Hz 自适应刷新。
- 连 AI Agent 都有自己的屏幕了。指定允许它操作的 Android 应用，让 Agent 通过本地或 SSH 接入，在隐藏的静音屏幕上干活，你照常使用手机。需要时可以接管应用，也可以让它把应用或做好的 Linux 文件交给桌面。

## 先跑起来

**ARM64 · Android 11 及以上 · 无需 Root**

1. [安装 xdesx](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)，通过无线调试或 Shizuku 完成授权。
2. 连接显示器，或选择「更多 → 在手机上使用桌面」。
3. 在桌面 **X** 菜单进入全局设置，安装 Ubuntu。

### 让 Agent 也来干点活

启用开放平台，并为需要操作的应用设置白名单。在 Agent 所在的设备上运行（需要 Node.js 22.20 或以上版本）：

~~~sh
npx skills add n2ray/xdesx -g
~~~

xdesx 命令应使用内置 Ubuntu 用户 `xdesk` 运行，而不是 root。[Agent 接入指南](MANUAL.zh-CN.md#6-让-agent-操作-android-应用) · [Skill](skills/xdesx/SKILL.md)

### 对，Steam 也能装

在 xdesx 的 Linux 终端中，以 `xdesk` 普通用户（非 root）查看[安装脚本](linux/steam/install-steam.sh)后运行：

~~~sh
curl -fsSL https://raw.githubusercontent.com/n2ray/xdesx/main/linux/steam/install-steam.sh | sh -s -- --proton
~~~

通过桌面菜单 **Steam (xdesx)** 或命令 `xdesx-steam` 启动。如果只需 Steam 客户端，省略 `--proton`。[安装说明与游戏兼容性](docs/steam.md)

先说几个限制：硬件加速、有线外屏和游戏兼容性取决于设备。Mac 屏幕共享需要 Apple 芯片、macOS 14 及以上版本，并支持高性能屏幕共享。开放平台需要 Android 14 及以上版本、Ubuntu 和无线调试授权。

[使用手册](MANUAL.zh-CN.md) · [发布说明](https://github.com/n2ray/xdesx/releases/latest) · [兼容性](COMPATIBILITY.md) · [文档索引](docs/README.md)

**安全提示：** 只安装可信软件、运行可信 Agent。Linux 程序共享一个 Android UID，部分浏览器沙箱已关闭。无线显示传输不加密。重置 Ubuntu 前请备份数据。[安全与隐私](docs/security.md)

## 感谢这些项目

xdesx 与 [XDesk](https://github.com/n2ray/xdesk) 同源，独立发布。感谢开源社区的贡献：Termux:X11、Termux Packages、X.Org、Xfce、Ubuntu、Debian、Mesa、Arm Vulkan WSI Layer、libhybris、termux-va、PipeWire、AOSP、Shizuku、libadb-android、scrcpy、libinput。Mac 共享的控制与输入消息格式来自 rootshell-vnc（MIT），见[实现与来源](docs/mac-share-provenance.md)。

[GPL-3.0-only](LICENSE) · [第三方许可声明](lorie-app/src/main/assets/licenses) · [提交反馈](https://github.com/n2ray/xdesx/issues)

