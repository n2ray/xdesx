## Screens, frame rate and battery

- The phone desktop runs at the panel's full refresh rate (120 Hz on the Xiaomi 15 Ultra) and is drawn straight to the screen, which takes far less work from the system compositor.
- Every screen keeps its own settings: phone portrait and landscape count as two screens, and each external display remembers its render resolution, UI size, frame rate limit and window positions. A new display starts with the defaults.
- New per-screen **frame rate limit** (Auto / 30 / 60 / 120) in Display settings. It holds the X desktop, Linux apps (GL and Vulkan, also with vsync off) and Windows games through Proton. At 30 fps the WebGL aquarium in Chrome used about 60% less CPU on the whole phone.
- When nobody sees the desktop (another app in front or the screen off), Linux apps slow to 5 frames per second. Programs, audio and downloads keep running; the desktop is back at full speed as soon as you return.
- A fullscreen game keeps its resolution when you plug in, unplug or rotate, letterboxed on the new screen; an option leaves fullscreen instead.

## Mac remote desktop and Android apps

- The Mac picture follows the current screen: it looks as large as the Linux desktop, in a window and fullscreen. The per-Mac size setting is gone.
- Android apps fullscreen use the screen's UI size and render resolution too.
- Cursors keep their size relative to the content everywhere: Mac remote desktop, external displays, Android apps fullscreen and Linux apps after a UI size change.

## Controls and fixes

- Portrait: the control strip moved to the top around the camera, away from the corners your hands hold.
- Keys held in game passthrough repeat correctly (WASD movement).
- Electron apps such as VS Code start in Ubuntu.
- Ubuntu uses all 8 CPU cores, and file paths (Wine prefixes, symlinks) resolve faster.
- Steam no longer freezes at start; Android apps in windows deliver a steady 60 fps; leaving an Android app's fullscreen no longer freezes the screen; task bar icons are sharp.
- Some Android 17 phones (OnePlus 15, HyperOS 4) do not let apps place windows on an external display. Support for those through a presentation window is being prepared as a separate test build.

## 屏幕、帧率与续航

- 手机桌面按屏幕最高刷新率运行（小米 15 Ultra 为 120 Hz），并直接画到屏幕上，系统合成的工作量大幅减少。
- 每块屏幕各自保存设置：手机竖屏和横屏算两块屏，每个外接屏都会记住自己的渲染分辨率、界面大小、帧率上限和窗口位置。新接的屏幕使用默认值。
- 显示设置新增按屏幕设置的**帧率上限**（自动 / 30 / 60 / 120），对 X 桌面、Linux 应用（GL 和 Vulkan，包括关闭垂直同步的）以及通过 Proton 运行的 Windows 游戏都有效。Chrome 里的 WebGL 鱼缸限到 30 帧时，整机 CPU 占用降低约 60%。
- 桌面不可见时（切到其他应用或息屏），Linux 应用降到每秒 5 帧。程序、音频和下载照常运行，回到桌面立即恢复。
- 全屏游戏在插拔外屏或旋转屏幕时保持原分辨率，在新屏幕上加黑边显示；也可选择改为退出全屏。

## Mac 远程桌面与安卓应用

- Mac 画面跟随当前屏幕：无论窗口还是全屏，看起来都和 Linux 桌面一样大。不再有单独的 Mac 尺寸设置。
- 安卓应用全屏时同样使用该屏幕的界面大小和渲染分辨率。
- 光标在各处都与内容保持相同比例：Mac 远程桌面、外接屏、安卓应用全屏，以及改了界面大小之后的 Linux 应用。

## 操作与修复

- 竖屏时控制条移到顶部摄像头两侧，双手握持时不再误触。
- 游戏直通模式下按住按键可以连续生效（WASD 移动）。
- VS Code 等 Electron 应用可以在 Ubuntu 中启动。
- Ubuntu 可以使用全部 8 个 CPU 核心，文件路径解析（Wine 前缀、符号链接）更快。
- Steam 启动不再卡死；安卓窗口稳定 60 帧；退出安卓应用全屏不再卡住画面；任务栏图标更清晰。
- 部分 Android 17 手机（一加 15、HyperOS 4）不允许应用在外接屏上放置窗口。通过演示窗口支持这类设备的方案正在准备，将以单独的测试版提供。
