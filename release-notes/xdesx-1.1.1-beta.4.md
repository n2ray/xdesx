# xdesx 1.1.1-beta.4

## 简体中文

beta.4 新增：

- 修复 beta.3 的问题：用 Proton 在 Steam 容器里运行的游戏启动后没有画面。

beta.3 已有：

- 修复 Ubuntu 程序退出时正好移动鼠标会卡死的问题。Steam 会因此留下一个没有窗口的进程，之后再也打不开。原因在系统的 X11 库里，修复对所有 ARM64 程序生效。转译运行的 x86 程序使用自己的 X11 库，不受这项修复影响。

beta.2 已有：

- 游戏退出时卡死、窗口已经关闭却还锁着鼠标时，xdesx 会在 2 秒后收回鼠标和键盘。以前整个桌面都点不动，直到卡死的进程结束。卡死的进程本身不会被结束。

beta.1 已有：

- 窗口不再被压到程序声明的最小尺寸以下，例如在竖屏的手机桌面上。放不下的部分会伸出桌面，按住 Alt 拖动窗口就能移进来，比桌面高的窗口也可以往上拖。窗口比桌面宽时，标题栏按钮仍留在屏幕内。没有声明最小尺寸的窗口仍会缩到桌面大小。
- 高通图形驱动：修复 Proton 需要缩放画面时，窗口一直是白色的问题，例如手机切到横屏后打开的战网。Turnip 驱动不受影响。
- 手册的故障排除里增加了窗口比桌面大时的处理方法。

以上修改还需要实机确认。

## English

New in beta.4:

- Fixes beta.3, where games that Proton runs in Steam's container started without a window.

Already in beta.3:

- An Ubuntu program no longer hangs when the mouse moves at the moment it exits. Steam left a process without a window behind this way and could not be started again. The cause is in the system's X11 libraries, and the fix applies to every ARM64 program. Translated x86 programs use their own X11 libraries and are not covered.

Already in beta.2:

- A game that hangs while it ends, with its window closed but the pointer still locked, loses the pointer and the keyboard after 2 seconds. Before, the whole desktop took no clicks until the hung process ended. The process itself is not ended.

Already in beta.1:

- A window is no longer made smaller than the minimum size its program declares, for example on the desktop of an upright phone. What does not fit reaches past the desktop: hold Alt and drag the window to bring it in, upwards too when the window is taller than the desktop. The title buttons of a window wider than the desktop stay in sight. A window that declares no minimum is still made to fit.
- Qualcomm graphics driver: windows no longer stay white when Proton has to scale their picture, as with Battle.net opened after the phone was turned to landscape. The Turnip driver was not affected.
- The manual's troubleshooting explains what to do with a window larger than the desktop.

These changes still need to be confirmed on a device.
