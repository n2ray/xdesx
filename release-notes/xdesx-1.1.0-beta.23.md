# xdesx 1.1.0-beta.23

## 简体中文

- 修改焦点在 Android 应用的窗口时的 Alt + 左键移动和 Alt + 右键调整大小（beta.22 中失效）：Alt 的状态现在直接从实体键盘读取，不再只依赖鼠标事件。键盘和鼠标合为一个设备时仍依赖鼠标事件。
- 再次尝试修改共享 Mac 全屏时的闪烁：beta.22 关闭视频解码器的帧率上报后，外屏仍会短暂切到 1280×1024。在已有的记录里，这只发生在手机屏幕退出空闲状态的瞬间，而且当时外屏上没有画面明确请求刷新率。现在全屏的 Mac 画面会像桌面一样一直请求刷新率。
- 共享 Mac 进入和退出全屏时，不再先改变原窗口的尺寸，以避免手机屏幕闪一下画面。
- 共享 Mac 全屏时也可以打开“键鼠直通”：使用顶部工具条、手机上的按钮或 Ctrl + Alt + G。打开后顶部工具条不再弹出，不会挡住 Mac 的菜单栏。再按 Ctrl + Alt + G 或轻触手机退出。

以上修改还需要实机确认。默认仍为兼容桌面。

## English

- Changes Alt+drag to move and Alt+right-drag to resize while the window of an Android app has the focus (broken in beta.22): the state of Alt is now read from the hardware keyboard itself and no longer only from the mouse events. A keyboard and mouse that are one device still depend on the mouse events.
- Another attempt at the flicker of a shared Mac in fullscreen: with the video decoder's frame rate reports off in beta.22, the external screen still switched to 1280x1024 for a moment. In the logs so far this happened only as the phone's screen left its idle state, while nothing on the external screen asked for a refresh rate. The picture of a Mac in fullscreen now always asks for one, like the desktop does.
- A shared Mac that enters or leaves fullscreen no longer has its window resized first, to avoid a picture flashing on the phone's screen.
- Keyboard and mouse passthrough is now available for a shared Mac in fullscreen: from the bar at the top, the button on the phone or Ctrl+Alt+G. While it is on, the bar at the top stays away and does not cover the Mac's menu bar. Press Ctrl+Alt+G again or tap the phone to leave it.

These changes still need to be confirmed on a device. The compatible desktop remains the default.
