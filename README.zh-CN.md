# xdesx

**在同一个桌面上，并排使用 Android 应用、Ubuntu 软件和 Mac 共享桌面。**

手机上跑 Ubuntu 浏览器，旁边开着 Android 聊天窗口，需要时连回局域网里的 Mac。接上显示器和键鼠就能办公，拔掉外屏后可以在手机上继续。

[官网](https://xdesx.app/) · [下载手机端](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [下载接收端](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) · [使用手册](MANUAL.zh-CN.md) · [发布说明](https://github.com/n2ray/xdesx/releases/latest) · [English](README.md)

![Android 模拟器中的 xdesx 1.2.0 横屏桌面，左侧是 Android 文件，右侧是 Ubuntu 终端](docs/img/xdesx-desktop.zh-CN.png)

## 能做什么

| 工作环境 | 应用运行在哪里 | 用法 |
| --- | --- | --- |
| Android | 手机本地 | 在窗口中使用聊天、邮件等应用，支持全屏 |
| Ubuntu | 手机内置，按需安装 | 用 APT 装软件，运行桌面浏览器、办公软件和开发工具 |
| Mac | 局域网中的 Mac | 仅支持具备「高性能」屏幕共享功能的 Mac（Apple 芯片，macOS 14 或更高版本），通过局域网传输画面、声音和键鼠操作 |

- **显示**　内屏、有线外屏、兼容的无线接收端，或 iPad 和电脑上的浏览器。每块屏幕分别记住分辨率、缩放和帧率上限。
- **桌面**　从 X 菜单添加 Android 原生小组件。手机横屏、竖屏和各台外接显示器分别保存布局。
- **输入**　直接触摸桌面、用手机当触摸板，或接上键盘鼠标。点键盘图标即可在当前应用中输入。授权后也可从浏览器操作桌面。Android 和 Linux 之间可复制粘贴文本。
- **开放平台**　需要 Android 14 或更高版本。Ubuntu 里的 Agent 可以用 `xdesx` 命令操作你加入白名单的 Android 应用。应用在看不见的静音屏幕上运行，不抢你的键盘和焦点，做完可以转到桌面由你接着用。默认关闭。[用法](MANUAL.zh-CN.md#6-让-agent-操作-android-应用)
- **音视频**　Linux 应用可使用手机的麦克风和摄像头。Chrome、Firefox 等可通过 VA-API 调用硬件解码器。

## 快速开始

**需要 Android 11 或更高版本的 ARM64 手机。** 无需 Root。有线外屏要求手机支持视频输出。

1. 在手机上安装 **xdesx.apk**，按提示用无线调试配对或通过已启动的 Shizuku 授权。重启手机后若输入失效，到「更多 → 连接与授权」检查服务状态。
2. 接上显示器，或点手机上的「更多 → 在手机上使用桌面」。
3. 需要 Linux 软件时，点桌面左上角的 **X**，再点菜单底部的齿轮，选择「Ubuntu / Linux → 安装 Ubuntu 核心」。

**升级到 [1.2.0](https://github.com/n2ray/xdesx/releases/tag/v1.2.0)**　先保存工作，再直接覆盖安装。当前桌面会话将结束，应用数据和 Ubuntu 环境会保留。桌面未自动恢复时，重新打开 xdesx 即可。使用 Android 接收端的用户请单独更新接收端。

**HyperOS**　按提示开启「USB 调试（安全设置）」。建议把 xdesx 加入「游戏加速」，减少系统限频导致的视频卡顿。

## 限制与安全

- **先备份。** 重置或删除 Ubuntu 会清空 Linux 主目录。请把重要文件备份到 Ubuntu 之外。
- **只安装可信软件。** Ubuntu 程序共享同一 Android UID、X11 显示和剪贴板。Chromium 和 Firefox 的部分沙箱保护已关闭。[安全与隐私](docs/security.md)
- **只运行你信任的 Agent。** 开放平台的应用白名单用来防止误操作，挡不住恶意程序。Agent 读到的页面内容可能会发给它使用的模型服务。[开放平台的边界](docs/security.md#开放平台)
- **无线接收器和浏览器显示都不加密。** 浏览器显示也没有配对码。请在自己的网络里使用，用完关掉。
- **兼容性因设备而异。** GPU 加速重点支持骁龙 Adreno。硬解取决于设备、编码格式和应用。高通原厂驱动首次播放视频偶尔掉帧，持续高负载 WebGL 会增加发热。
- 部分 Qt 应用需要另装 fcitx5 才能输入中文。Steam 和游戏的兼容性因设备和游戏而异。

## 工作原理

```mermaid
flowchart TD
    A["Android 应用"] -->|虚拟显示| X["xdesx 桌面 · X11 / xdesx-wm / xdesx-panel"]
    U["Ubuntu 应用 · Burrow"] -->|X11| X
    M["局域网中的 Mac"] -->|屏幕共享| X
    X --> P["手机内屏"]
    X --> D["有线外屏"]
    X --> R["无线接收端"]
    X --> B["网页浏览器"]
```

| 组件 | 实现 |
| --- | --- |
| 桌面 | 内置 X 服务器、自己的窗口管理器 xdesx-wm，以及独立的 xdesx-panel 面板 |
| Linux | [Burrow](https://github.com/n2ray/burrow) 通过 seccomp trap 提供系统调用兼容，Ubuntu 与 Android 共享内核，无需 ptrace |
| 图形 | Mesa Zink 将 OpenGL 转为 Vulkan。默认使用 Turnip，兼容设备可通过 [libhybris 与 WSI](linux/vendor-wsi/README.md) 使用高通原厂驱动 |
| 音视频 | PipeWire 处理音频，[VA-API 桥接层](linux/hwvideo/README.md) 将视频解码交给 Android MediaCodec |

<details>
<summary>如何为单个程序选择 Turnip</summary>

在「全局设置 → Ubuntu / Linux → 图形驱动」通过渲染测试后，可切换到高通原厂驱动。先保存工作，再重启 Ubuntu。

在原厂会话里，完全退出 Firefox 后，在桌面终端运行以下命令即可单独用 Turnip 启动它。其他程序仍使用原厂驱动。

```sh
xdesx-gpu-run turnip firefox
```

</details>

## 致谢与许可

xdesx 与 [XDesk](https://github.com/n2ray/xdesk) 同源，独立发布。xdesx 团队负责桌面与多屏集成、Burrow、窗口和面板适配，以及图形、音视频和输入桥接。

感谢以下项目的开发者和维护者。

- **桌面与系统**　Termux:X11、Termux Packages、X.Org、Xfce、Ubuntu、Debian
- **图形与音视频**　Mesa、Arm Vulkan WSI Layer、libhybris、termux-va、PipeWire
- **Android 与输入**　AOSP、Shizuku、libadb-android、scrcpy、libinput
- **Mac 共享**　控制记录及键鼠消息格式来自 rootshell-vnc（MIT）。[实现与来源](docs/mac-share-provenance.md)

[GPL-3.0-only](LICENSE) · [第三方许可声明](lorie-app/src/main/assets/licenses) · [文档索引](docs/README.md) · [已知问题](COMPATIBILITY.md) · [提交反馈](https://github.com/n2ray/xdesx/issues)

反馈时请附手机型号、Android 版本、显示器连接方式和复现步骤。
