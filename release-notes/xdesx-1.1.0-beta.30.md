# xdesx 1.1.0-beta.30

## 简体中文

- 外接键盘按住 Ctrl 时，输入法提交的文字不再变成快捷键。以前用 Ctrl + 空格切换输入法时，还没上屏的拼音可能在终端里触发 Ctrl + S，让终端看起来无法输入。拷贝、粘贴等快捷键不变。
- 窗口管理器卡住不动时，约 10 秒后会自动重新启动，打开的窗口和应用保留。以前只有它意外退出时才会重新启动。

以上修改还需要实机确认。

## English

- Text that an input method commits while Ctrl is held on an external keyboard no longer turns into shortcuts. Switching the input method with Ctrl + Space before the pinyin was committed could send Ctrl + S to a terminal, which then seemed to ignore the keyboard. Copy, paste and other shortcuts work as before.
- If the window manager hangs, it starts again by itself after about 10 seconds. Windows and applications stay open. Until now this only happened when it ended unexpectedly.

These changes still need to be confirmed on a device.
