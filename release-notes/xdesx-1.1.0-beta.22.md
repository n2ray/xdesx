# xdesx 1.1.0-beta.22

## 简体中文

- 修改拖动时的双光标和画面停顿：连着实体键盘时，键盘在桌面和 Android 应用的窗口之间切换，HyperOS 会用一张带光标的截图盖住外屏。现在外屏上始终留有一个 xdesx 自己的虚拟键盘（不发送按键），并且用鼠标拖动窗口时不再切换键盘。焦点在 Android 应用的窗口时，用鼠标打开的 Linux 菜单可能不能用键盘操作，与 beta.20 相同。
- 修改共享 Mac 全屏时的 Alt + Tab：按键先交给 Mac，用来切换 Mac 自己的应用。其他系统快捷键也可能因此先进入 Mac（需要系统提供键盘捕获接口）。
- 尝试修改共享 Mac 全屏时的闪烁：在 HyperOS 上，外屏会短暂切到 1280×1024 再恢复，每次都紧跟系统视频解码器的一次帧率上报。现在关闭这种上报，HyperOS 自带的视频画质增强也会随之对共享 Mac 的画面关闭。为什么只在全屏时发生还没有查清。
- 共享的 Mac 进入显示器睡眠时，最后一帧可能是整片粉红色。现在会更早显示“已休眠，点击恢复”的提示，有正常画面后自动消失。

以上修改还需要实机确认。默认仍为兼容桌面。

## English

- Changes the second pointer and the frozen picture while dragging: with a hardware keyboard connected, HyperOS covers the external screen with a screenshot, pointer included, whenever the keyboard moves between the desktop and the window of an Android app. A virtual keyboard of xdesx that sends no keys now always stays on the external screen, and dragging a window with the mouse no longer moves the keyboard. While the window of an Android app has the focus, a Linux menu opened with the mouse may not take the keyboard, as in beta.20.
- Changes Alt+Tab with a shared Mac in fullscreen: the keys go to the Mac first and switch its own applications. Other system shortcuts may go to the Mac as well (this needs the system's keyboard capture interface).
- Tries to stop the flicker of a shared Mac in fullscreen: on HyperOS the external screen switched to 1280x1024 and back for a moment, each time right after the system's video decoder had reported a frame rate. These reports are now off, and with them HyperOS's own video enhancement for the picture of the shared Mac. Why it happens only in fullscreen is not known yet.
- When the display of a shared Mac goes to sleep, its last frame can be solid pink. The notice that the Mac is asleep now appears earlier in that case, and goes away by itself when a normal picture arrives.

These changes still need to be confirmed on a device. The compatible desktop remains the default.
