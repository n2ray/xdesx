# xdesx 1.1.0-beta.29

## 简体中文

- 桌面只使用 xdesx 自己的窗口管理器，xfwm4 已从安装包中移除。每次启动都直接进入新桌面，不再需要选择。
- 窗口管理器意外退出时会自动重新启动，打开的窗口和应用保留，最小化的窗口仍保持最小化。短时间内多次退出时，桌面会改用简化显示，并提示先保存工作。
- 设置中移除了「窗口管理器」「在这台外屏上自动使用新桌面」和「统一 GPU 合成」。以前保存的选择不再起作用。
- 手机「更多 → 桌面显示恢复」改为「恢复显示」：只影响当前桌面，重新打开后恢复默认，应用保持打开。

以上修改还需要实机确认。

## English

- The desktop only uses xdesx's own window manager. xfwm4 is no longer in the package. Every start opens the new desktop, and there is nothing to choose.
- If the window manager ends unexpectedly, it starts again by itself. Windows and applications stay open, and minimized windows stay minimized. If it ends several times within a short time, the desktop changes to a simplified display and asks you to save your work.
- The settings "Window manager", "Use the new desktop automatically on this display" and "Unified GPU composition" are gone. Choices saved earlier have no effect.
- More → Desktop recovery on the phone now offers "Restore display". It only affects the current desktop, the next start returns to the default, and applications stay open.

These changes still need to be confirmed on a device.
