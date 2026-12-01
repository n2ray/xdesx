## Ubuntu graphics and games

- Ubuntu apps on the tested Xiaomi 15 Ultra (Adreno 830) can use Qualcomm’s Vulkan driver and Zink for OpenGL. The GPU runtime ships with the APK. Upgrade over 0.1.3 and keep your Ubuntu r2 installation, apps and existing driver choice.
- Choose a driver per desktop app or Steam game. Compatibility Profiles can match installed apps against the GitHub catalog, show test notes and missing dependencies, and import or export one editable TOML per app. Existing personal profiles prompt before replacement.
- Linux games on HDMI can capture relative mouse movement and held keys. Right-click a panel task to move its window or enable a system title bar for Linux apps. Steam, Proton and games are installed separately. Townscaper and Counter-Strike 1.6 have tested configurations.

## Fixes

- Corrected red/blue channel swaps in Vulkan window presentation, corrupted web content while scrolling in Ubuntu Chrome, and missing Blender menu text on both OpenGL and native Vulkan. Fixed a GPU path-tracing shader issue seen in SolidCraft on the tested Qualcomm driver.
- Ubuntu Chrome can use Qualcomm WebGL and VA-API video decoding together. Verified 3840×2160 AV1 hardware decoding on the Xiaomi. Sustained playback frame rate depends on the device and workload.
- Fixed repeated SDL2 input-monitor initialization that delayed SuperTuxKart loading. Improved Burrow’s handling of thread-exit locks for Steam and Vulkan memory mapping for 32-bit Wine games.

[Application profiles](https://github.com/n2ray/xdesx/tree/v0.2.0/profiles) · [Steam setup](https://github.com/n2ray/xdesx/blob/v0.2.0/docs/steam.md#english)

## Ubuntu 图形与游戏

- 小米 15 Ultra（Adreno 830）已实测支持 Ubuntu 调用高通原厂 Vulkan 驱动，OpenGL 应用可通过 Zink 加速。图形运行库随 APK 更新。从 0.1.3 覆盖升级即可，原有 Ubuntu r2、应用和已选驱动均可保留。
- 桌面应用和 Steam 游戏可单独选驱动。「应用兼容性配置」可从 GitHub 匹配已安装的应用，查看实测环境、备注和缺少的依赖。每个应用一份 TOML，可手改、导入、导出；覆盖个人配置前会询问。
- HDMI 下的 Linux 游戏支持实体鼠标相对移动和键盘持续按住。右键顶部面板的应用块可移动窗口，也可为 Linux 应用启用系统标题栏。Steam、Proton 和游戏按需另装，已提供 Townscaper 和 CS 1.6 的实测配置。

## 修复

- 修正 Vulkan 窗口红蓝通道颠倒、Ubuntu Chrome 滚动网页时画面错乱，以及 Blender 在 OpenGL 和原生 Vulkan 下菜单文字消失的问题。修复实测高通驱动上导致 SolidCraft GPU 路径追踪白屏的着色器问题。
- Ubuntu Chrome 可同时使用高通原厂 WebGL 和 VA-API 视频硬解。小米实测能硬解 3840×2160 AV1；持续播放帧率仍取决于设备和负载。
- 修复 SDL2 反复初始化输入监听导致 SuperTuxKart 加载缓慢。改进 Steam 所需的 Burrow 线程退出锁恢复，以及 32 位 Wine 游戏的 Vulkan 内存映射。

[应用配置库](https://github.com/n2ray/xdesx/tree/v0.2.0/profiles) · [Steam 安装与实测](https://github.com/n2ray/xdesx/blob/v0.2.0/docs/steam.md#中文)
