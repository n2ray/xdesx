# xdesx 1.1.0-beta.25

## 简体中文

这一版重做了外接键盘的输入路线：由一个地方决定键盘归谁，取代 beta.21 到 beta.24 的零散修补。

- 桌面运行时始终由桌面接管外接键盘，不再取决于窗口焦点。Alt 拖动和缩放 Android 窗口不需要先启动 Linux 程序，按住 Alt 可以连续操作。
- 共享 Mac 全屏时，按键直接发给 Mac，手机的输入法和快捷键不再参与，中文使用 Mac 自己的输入法。键鼠直通打开或关闭时键盘都一样，开关只决定顶部工具条是否弹出。
- 共享 Mac 全屏时，Alt + Tab 按 Option + Tab 原样发送。打开“修饰键翻译”时，Ctrl + Tab 切换 Mac 的应用，Win + Tab 发送 Control + Tab。
- 密码框、手机上的输入框和全屏的 Android 应用仍由 Android 处理键盘。

以上修改还需要实机确认。默认仍为兼容桌面。

## English

This build reworks the route of an external keyboard: one place decides who has it, in place of the separate fixes of beta.21 to beta.24.

- While the desktop runs it always has the external keyboard, whichever window has the focus. Alt+drag moves and resizes the windows of Android apps without a Linux program having been started, and works repeatedly while Alt is held.
- With a shared Mac in fullscreen, keys go straight to the Mac. The phone's input method and shortcuts no longer take part; use the Mac's own input method for Chinese. The keyboard behaves the same with passthrough on or off: the switch only decides whether the bar at the top appears.
- With a shared Mac in fullscreen, Alt+Tab is sent as Option+Tab. With modifier translation on, Ctrl+Tab switches the Mac's apps and Win+Tab is sent as Control+Tab.
- Password fields, text fields on the phone and Android apps in fullscreen still get the keyboard from Android.

These changes still need to be confirmed on a device. The compatible desktop remains the default.
