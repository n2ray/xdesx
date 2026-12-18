# xdesx 1.1.0-beta.24

## 简体中文

- 修复焦点在 Android 应用的窗口时，按住 Alt 只有第一次移动或调整大小有效：松开鼠标时不再提前松开 Alt，可以一直按着 Alt 连续操作。
- 修复共享 Mac 进入全屏后键盘有时没有反应：窗口移到外屏时，系统可能先通知得到焦点、再通知失去焦点，按键随后被丢弃。现在窗口会重新申请焦点。
- 共享 Mac 全屏时的闪烁：beta.23 中请求刷新率的修改没有生效，因为画面在进入全屏之前就已创建。现在进入全屏后也会请求。这能否消除闪烁还需要实机确认。

以上修改还需要实机确认。默认仍为兼容桌面。

## English

- Fixes Alt+drag working only once per press of Alt while the window of an Android app has the focus: releasing the mouse button no longer releases Alt early, so several moves and resizes can follow with Alt held down.
- Fixes the keyboard sometimes being dead after a shared Mac enters fullscreen: as the window moves to the external screen, the system may report the focus as gained first and as lost second, and the keys were then dropped. The window now asks for the focus again.
- Flicker of a shared Mac in fullscreen: the refresh rate request added in beta.23 had no effect, because the picture is created before it enters fullscreen. It is now made after entering fullscreen too. Whether this ends the flicker still needs to be confirmed on a device.

These changes still need to be confirmed on a device. The compatible desktop remains the default.
