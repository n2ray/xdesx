# xdesx 1.1.0-beta.14

## 简体中文

- 可以让 xdesx 记住一台有线外屏。先试用新桌面，确认窗口、菜单和全屏正常后，在「全局设置 → 桌面与窗口」勾选「在这台外屏上自动使用新桌面」。以后连接这台外屏启动时会自动进入新桌面。更换外屏、分辨率、刷新率或升级 Android 后需要重新确认。
- 新窗口管理器意外退出时，由 xfwm4 接管，已打开的应用继续运行，最小化的窗口也会保留。桌面会提示先保存工作。此前这种情况只能结束整个桌面。
- 窗口合成线程改用显示优先级运行，减少后台任务抢占。
- 内屏使用 Mac 密码框时可以弹出手机输入法（beta.13 起）。
- 统一 GPU 合成仍是仅下次启动的实验选项。新增分段计时和性能提示对照，仅用于诊断。

默认仍为兼容桌面。外接键盘登录、外屏反复插拔、长时间稳定性和 GPU 实验的效果仍需设备验收。

## English

- xdesx can remember a wired display. Try the new desktop first. Once windows, menus and full screen look right, tick "Use the new desktop automatically on this display" in Settings → Desktop & Windows. A different display, resolution, refresh rate or Android version needs a new confirmation.
- If the new window manager ends unexpectedly, xfwm4 takes over. Open applications keep running, including minimized windows, and a notice asks you to save your work. Until now the whole desktop had to be ended.
- The thread that composes windows now runs at display priority, so background work interrupts it less.
- The phone keyboard can be used in the Mac password field on the inner screen (since beta.13).
- Unified GPU composition remains a one-start experiment. Stage timing and performance hints were added for diagnosis only.

The compatible desktop remains the default. External keyboard sign-in, repeated display reconnection, long-run stability and the effect of the GPU experiment still need hardware validation.
