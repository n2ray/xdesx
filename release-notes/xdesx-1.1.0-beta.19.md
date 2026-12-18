# xdesx 1.1.0-beta.19

## 简体中文

- 修改外屏切换：xdesx 更新后第一次打开时，外屏的显示窗口可能过早关闭，桌面因此留在手机上。现在会先等系统把窗口移到正确的屏幕。
- 切换外屏失败后，退出桌面再打开 xdesx 会重新尝试这块外屏。此前必须重新插拔外屏线或重启 xdesx 进程，否则外屏一直只有镜像。
- 包含 beta.18 的手机横屏触控板修改。

以上修改还需要实机确认。默认仍为兼容桌面。

## English

- Changes the switch to an external display: the first time xdesx was opened after an update, its window for the external display could close too early, which left the desktop on the phone. xdesx now waits for the system to move the window to the right display.
- After a failed switch, exiting the desktop and opening xdesx again now retries that display. Before, the display kept mirroring the phone until it was reconnected or the xdesx process restarted.
- Includes the landscape touchpad change from beta.18.

These changes still need to be confirmed on a device. The compatible desktop remains the default.
