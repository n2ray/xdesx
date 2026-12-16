# xdesx 1.1.0-beta.3

## 简体中文

在「全局设置 → 桌面与窗口 → 窗口管理器」选择试用一次或每次启动新桌面。保存工作，退出并重新打开桌面。默认仍为兼容桌面。

- 新桌面提供标题栏、拖边缩放、左右贴靠、任务栏贴靠菜单和窗口切换。首次打开的终端会按工作区和字符大小调整。应用自带的标题栏继续保留。
- Alt + Tab 切换窗口，Shift 反向切换。Super + 左右方向键贴靠，上键最大化，下键还原或最小化。Alt + F4 请求关闭，Alt + F11 切换全屏。
- Android 应用沿用原有代理窗口。切换焦点、结束全屏和拔掉外屏时清理旧输入目标与按键状态。
- 显示重新就绪或窗口资源恢复后，独立图层可以自动重连。手动选择 XRender 会保持到主动重新启用或本次桌面结束。
- 若外屏异常，打开手机「更多 → 桌面显示恢复」。它会尝试让当前桌面使用 XRender，并将下次启动改回兼容桌面。当前应用不会因此关闭。

独立图层上限为 24 个，包含标题栏和菜单。双缓冲预算为 192 MiB。外屏混合办公、中文输入法、投屏和功耗仍需设备验收。

## English

Choose the new window manager for one start or every start in Settings → Desktop & Windows. Save your work and restart the desktop. The compatible desktop remains the default.

The new manager adds window frames, edge resizing and tiling, taskbar positioning, Alt+Tab and Super+arrow shortcuts. Display changes can resume individual layers. Choosing XRender manually keeps it selected for the session until you re-enable layers. More → Desktop recovery on the phone requests XRender immediately and restores the compatible desktop for future starts without closing applications.

Android apps keep their virtual displays and X proxies. The layer budget includes title bars and menus. External displays, mixed workloads, IME behavior, casting and power still need hardware validation.
