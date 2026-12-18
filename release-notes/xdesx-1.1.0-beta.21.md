# xdesx 1.1.0-beta.21

## 简体中文

- 修改 HyperOS 上的闪屏：beta.20 的改法不够，还原 Android 应用的窗口，以及最大化、还原共享 Mac 的窗口时，手机屏仍会闪一下。现在这些窗口分两步缩放，避开系统动画出错的情况。外屏上可能短暂出现中间尺寸。其他系统不受影响。
- 修改 Alt + Tab：Android 会自己处理这个组合键，桌面收不到，应用里只剩单独的 Tab。现在焦点在 Linux 窗口时，桌面先收到按键，其他系统快捷键也可能因此先进入 Linux 桌面（需要系统提供键盘捕获接口）。焦点在 Android 应用的窗口时，xdesx 在后台识别 Alt + Tab 和 Alt + Shift + Tab，再打开桌面的切换列表；不记录按键。共享的 Mac 窗口沿用原来的处理。
- 实验桌面里，焦点已经在 Android 应用的窗口上时，也可以用 Alt + 左键移动、用 Alt + 右键调整大小。只认左 Alt。

新增权限“捕获按键”（CAPTURE_KEYBOARD），用于上面的 Alt + Tab，安装时自动授予。

以上修改还需要实机确认。默认仍为兼容桌面。

## English

- Changes the flash on HyperOS again: the change in beta.20 was not enough. Restoring the window of an Android app, and maximizing or restoring the window of a shared Mac, still flashed on the phone's screen. These windows are now resized in two steps, which avoids the case the system's animation gets wrong. The size in between may be visible on the external screen for a moment. Other systems are not affected.
- Changes Alt+Tab: Android handles this shortcut itself, so the desktop did not get it and applications received a lone Tab. With a Linux window focused the desktop now gets the keys first, and other system shortcuts may go to the Linux desktop as well (this needs the system's keyboard capture interface). With the window of an Android app focused, xdesx recognizes Alt+Tab and Alt+Shift+Tab in the background and opens the desktop's window list; it does not record keys. Windows of a shared Mac work as before.
- In the experimental desktop, Alt with the left button (move) and the right button (resize) now also works while the window of an Android app already has the focus. Left Alt only.

Adds the permission CAPTURE_KEYBOARD for the Alt+Tab change above. It is granted at installation.

These changes still need to be confirmed on a device. The compatible desktop remains the default.
