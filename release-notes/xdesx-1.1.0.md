## xdesx 1.1.0

这一版换上了 xdesx 自己的窗口管理器，桌面也可以在 iPad 或电脑的浏览器里显示和操作。

- **新的窗口管理器**　窗口可以贴靠到半屏或四角，Alt + Tab 显示窗口预览，Super + D 显示桌面，支持窗口置顶。按住 Alt 可以从窗口内任意位置拖动或缩放，Android 应用的窗口也可以。窗口管理器或面板意外退出时会自动重启，打开的程序保留。原来的 xfwm4 已移除。
- **用浏览器显示桌面**　在「更多 → 无线显示」里打开「允许浏览器连接」，用浏览器打开列出的网址，就能看到桌面并听到声音。在手机上允许后，平板可以用触屏或触控板手势操作，电脑可以直接用自己的键盘和鼠标。
- **无线显示**　接收器和浏览器合并到同一页，同一时间只用一个。接上有线外屏后，桌面会转到外屏。
- **共享 Mac**　外接键盘在全屏时直接发给 Mac，可以用 Mac 自己的输入法和快捷键。密码错误或连接失败时，外屏上也有提示。网络断开后会尝试自动重连。
- **手机触控板和功能键条**　按住 Alt 双指拖动可以调整窗口大小。功能键条可以保存多套方案，并增加了 Mac 按键、复制粘贴和常用符号。横屏时，工具条上可以切换触控板。
- **Ubuntu**　安装、重置和断网后的恢复更可靠。新装的 Android 应用会直接出现在启动器里。
- **外屏和闪屏**　修复横屏冷启动时触控板只占一部分、切换外屏失败后停在镜像，以及 HyperOS 上缩放窗口时的多处闪屏。

**浏览器显示没有配对码，也没有加密。** 开关打开时，能访问网址的人都能看到桌面。请在自己的网络里使用，用完关掉。[安全与隐私](https://github.com/n2ray/xdesx/blob/v1.1.0/docs/security.md)

**升级前请先保存工作，安装会结束桌面。** 在手机上覆盖安装 `xdesx.apk`，已有的 Ubuntu 环境会保留。使用无线接收器时，在接收设备上也安装这一版的 `xdesx-receiver.apk`。浏览器和有线外屏不需要安装接收端。

[使用手册](https://github.com/n2ray/xdesx/blob/v1.1.0/MANUAL.zh-CN.md) · [完整改动](https://github.com/n2ray/xdesx/compare/v1.0.3...v1.1.0)

## English

This release brings xdesx's own window manager, and a desktop you can see and use in a browser on an iPad or computer.

- **A new window manager** tiles windows to halves and quarters, previews them in Alt+Tab, shows the desktop with Super+D and keeps chosen windows on top. Hold Alt to drag or resize a window from anywhere inside it, Android app windows included. If the window manager or panel ends unexpectedly, it restarts and your programs stay open. xfwm4 is gone.
- **The desktop in a browser** Turn on **Allow a browser to connect** in **More → Wireless display** and open one of the listed addresses to get the desktop and its sound. Once you allow it on the phone, a tablet can work the desktop by touch or with trackpad gestures, and a computer with its own keyboard and mouse.
- **Wireless display** puts the receiver and the browser on one page, one at a time. A wired display takes the desktop when you plug it in.
- **Shared Mac** A physical keyboard goes straight to the Mac in full screen, with the Mac's own input methods and shortcuts. Wrong passwords and failed connections are now also shown on the external display. A session that loses the network tries to reconnect.
- **Phone trackpad and function keys** Hold Alt and drag with two fingers to resize a window. The key bar keeps several named profiles and has new Mac, clipboard and symbol keys. In landscape, the toolbar switches the trackpad.
- **Ubuntu** installs, resets and recovers from a lost network more reliably. Newly installed Android apps appear in the launcher right away.
- **External displays** Fixed a trackpad that filled only part of the phone after a landscape start, a display that stayed mirrored after a failed switch, and several flashes on HyperOS when windows change size.

**The browser display has no pairing code and no encryption.** While its switch is on, anyone who can reach the address sees the desktop. Use it on your own network and turn it off when you are done. [Security and privacy](https://github.com/n2ray/xdesx/blob/v1.1.0/docs/security.md)

**Save your work before updating. The desktop will end.** Install `xdesx.apk` over the existing phone app to keep your Ubuntu environment. If you use the wireless receiver, also install this version's `xdesx-receiver.apk` on the receiving device. Browsers and wired displays need no receiver app.

[User manual](https://github.com/n2ray/xdesx/blob/v1.1.0/MANUAL.md) · [Full changelog](https://github.com/n2ray/xdesx/compare/v1.0.3...v1.1.0)
