# xdesx

**手机，就是电脑。**

把 Android 手机变成一台桌面工作站：真正的 Ubuntu 软件、Android 原生应用，以及远程 Mac 窗口，都能在同一个桌面里使用。无需 Root。

[官网](https://xdesx.app/) · [下载 APK](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [无线接收端](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) · [English](README.md)

![xdesx 桌面中的 Android 和 Ubuntu 应用并排运行](docs/img/xdesx-desktop.zh-CN.png)

## xdesx 有什么不同？

- **真正运行在手机上的 Linux。** 内置 ARM64 Ubuntu 环境，通过 APT 安装桌面浏览器、办公软件和开发工具。[Burrow](https://github.com/n2ray/burrow) 让 Linux 程序直接使用 Android 内核，不需要虚拟机，也不需要基于 ptrace 的 PRoot。
- **充分利用手机硬件。** 兼容的 Adreno GPU 支持 OpenGL、Vulkan 加速，可选 Mesa Turnip 或高通原厂驱动。Linux 应用还能使用硬件视频解码以及手机的摄像头和麦克风。
- **Android、Ubuntu 和 Mac 同屏协作。** Android 原生应用、Linux 窗口与 Mac 高性能屏幕共享可以并排使用。Mac 软件仍在 Mac 上运行，画面、声音和键鼠操作通过局域网传输，无需在 Mac 上安装专用客户端。
- **走到哪里，桌面就在哪里。** 支持手机内屏、USB-C/HDMI 外屏、Android 无线接收端，以及 iPad 或电脑浏览器。拔掉显示器，回到手机继续工作。支持触摸、触摸板、键鼠、Android 原生小组件和兼容主屏的 120 Hz 自适应刷新。
- **让 AI Agent 操作 Android 应用。** 通过可选的开放平台，让自己的 Agent 或脚本在隐藏的静音屏幕上操作白名单应用。Agent 可以在手机本地运行，也可以通过 SSH 接入，需要时随时接管应用。[Agent 指南](MANUAL.zh-CN.md#6-让-agent-操作-android-应用) · [xdesx Skill](skills/xdesx/SKILL.md)

## 快速开始

**ARM64 · Android 11 及以上 · 无需 Root**

1. [安装 xdesx](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)，通过无线调试或 Shizuku 完成授权。
2. 连接显示器，或选择「更多 → 在手机上使用桌面」。
3. 在桌面 **X** 菜单进入全局设置，需要 Linux 软件时安装 Ubuntu。

硬件加速和有线外屏支持取决于设备。Mac 屏幕共享需要 Apple 芯片、macOS 14 及以上版本，并支持高性能屏幕共享。开放平台需要 Android 14 及以上版本、Ubuntu 和无线调试授权。

[使用手册](MANUAL.zh-CN.md) · [发布说明](https://github.com/n2ray/xdesx/releases/latest) · [兼容性](COMPATIBILITY.md) · [文档索引](docs/README.md)

**安全提示：** 只安装可信软件、运行可信 Agent。Linux 程序共享一个 Android UID，部分浏览器沙箱已关闭。无线显示传输不加密。重置 Ubuntu 前请备份数据。[安全与隐私](docs/security.md)

## 开源与致谢

xdesx 与 [XDesk](https://github.com/n2ray/xdesk) 同源，独立发布。感谢开源社区的贡献：Termux:X11、Termux Packages、X.Org、Xfce、Ubuntu、Debian、Mesa、Arm Vulkan WSI Layer、libhybris、termux-va、PipeWire、AOSP、Shizuku、libadb-android、scrcpy、libinput。Mac 共享的控制与输入消息格式来自 rootshell-vnc（MIT），见[实现与来源](docs/mac-share-provenance.md)。

[GPL-3.0-only](LICENSE) · [第三方许可声明](lorie-app/src/main/assets/licenses) · [提交反馈](https://github.com/n2ray/xdesx/issues)
