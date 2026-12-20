## xdesx 1.1.1

这一版修复 1.1.0 的几处问题，主要影响 Steam 和 Windows 游戏，以及竖屏下的窗口。

- **程序退出时卡死**　Ubuntu 程序退出时如果正好在移动鼠标，可能会一直卡住。Steam 会因此留下一个没有窗口的进程，之后再也打不开。原因在系统的 X11 库里，修复对所有 ARM64 程序生效，也包括在 Steam 容器里运行的。转译运行的 x86 程序使用自己的 X11 库，不受这项修复影响。
- **游戏卡死后点不动桌面**　游戏的窗口已经关闭、进程却卡住并锁着鼠标时，xdesx 会在 2 秒后收回鼠标和键盘。卡死的进程本身不会被结束。
- **窗口按钮被切掉**　窗口不再被压到程序声明的最小尺寸以下，例如在竖屏的手机桌面上。放不下的部分会伸出桌面，按住 Alt 拖动窗口就能移进来。标题栏按钮会留在屏幕内。
- **高通图形驱动**　修复 Proton 需要缩放画面时窗口一直是白色的问题，例如手机切到横屏后打开的战网。Turnip 驱动不受影响。

**升级前请先保存工作，安装会结束桌面。** 在手机上覆盖安装 `xdesx.apk`，已有的 Ubuntu 环境会保留。无线接收器与 1.1.0 相比没有改动，已经装了 1.1.0 的接收设备不必更新。

[使用手册](https://github.com/n2ray/xdesx/blob/v1.1.1/MANUAL.zh-CN.md) · [完整改动](https://github.com/n2ray/xdesx/compare/v1.1.0...v1.1.1)

## English

This release fixes several problems in 1.1.0, mostly with Steam and Windows games, and with windows on an upright phone.

- **Programs that hang on exit** An Ubuntu program could hang for good when the mouse moved at the moment it exited. Steam left a process without a window behind this way and could not be started again. The cause is in the system's X11 libraries, and the fix applies to every ARM64 program, those in Steam's container included. Translated x86 programs use their own X11 libraries and are not covered.
- **A desktop that takes no clicks after a game hangs** When a game has closed its window but its process hangs and still holds the pointer, xdesx takes the pointer and the keyboard back after 2 seconds. The process itself is not ended.
- **Window buttons that were cut off** A window is no longer made smaller than the minimum size its program declares, for example on the desktop of an upright phone. What does not fit reaches past the desktop: hold Alt and drag the window to bring it in. The title buttons stay in sight.
- **Qualcomm graphics driver** Windows no longer stay white when Proton has to scale their picture, as with Battle.net opened after the phone was turned to landscape. The Turnip driver was not affected.

**Save your work before updating. The desktop will end.** Install `xdesx.apk` over the existing phone app to keep your Ubuntu environment. The wireless receiver has not changed since 1.1.0, so a receiving device that has 1.1.0 needs no update.

[User manual](https://github.com/n2ray/xdesx/blob/v1.1.1/MANUAL.md) · [Full changelog](https://github.com/n2ray/xdesx/compare/v1.1.0...v1.1.1)
