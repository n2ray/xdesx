## 简体中文

**升级前请先保存工作。** 在手机上用 `xdesx.apk` 覆盖安装，当前桌面会话将结束，应用数据和 Ubuntu 环境会保留。请勿先卸载。升级后如桌面未自动恢复，请从手机主屏幕重新打开 xdesx 启动桌面，无需重装 Ubuntu。使用 Android 接收端时，也请在接收设备上更新 `xdesx-receiver.apk`，以同步滚动设置。

**Android 17 及以上的本地网络权限**　首次使用无线显示、Mac 屏幕共享、局域网发现或向局域网开放 Ubuntu SSH 时，xdesx 会按需请求「本地网络」权限。拒绝后仍可使用不依赖局域网的功能。

### 桌面与手机

- **启动菜单与设置**　重新设计顶栏、启动菜单、控制中心、通知和全局设置，并更新车机、网页和接收端图标。点击顶栏中带数字的应用图标可切换同一应用的多个窗口。图标下的短横线标记当前应用。「自然滚动」和「记住窗口布局」在窄窗口里也使用滑动开关。
- **小组件与背景**　右键桌面空白处，按应用浏览或搜索 Android 原生小组件。可直接在桌面移动、调整大小或移除，放置时吸附网格并避开其他组件。手机横屏、竖屏和各外屏分别保存布局。背景可选内置明暗壁纸、自选图片或纯色。共享屏幕前请检查小组件里的私人信息。
- **直接触屏**　手机、车机、触控外屏和获准控制的浏览器、Android 接收端共用桌面触控逻辑。接收端需更新两端并在手机「无线显示」中允许本次触控。手指按下时以小圆点提示落点，抬手后圆点消失，移动触摸板或鼠标即可恢复箭头。更容易拖动窗口边角和点中桌面小按钮，关闭按钮保留原来的点击范围。顶栏和启动菜单不再弹出重复的文字提示。
- **手机工具条**　按钮避开摄像头开孔，浅色和深色模式下都更容易辨认激活状态。竖屏功能键条位于触摸板上方，横屏时可拖动左侧抓手移动。横滑可查看更多按键。
- **全屏与网页控制**　应用全屏时移除了顶部下拉菜单。点手机工具条的「退出全屏」，或在连接手机的实体键盘上按 Super + F11 返回窗口。使用浏览器无线显示时，点击页面顶部中央的箭头展开工具条，鼠标经过时保持收起。

### 显示、输入与连接

- **键盘输入**　点击 Android 应用的输入框后，如果软键盘没有自动弹出，可点手机工具条的「键盘」按钮手动打开，再点一次收起。改善了切换窗口时的输入焦点交接。蓝牙或 USB 键盘断开后，xdesx 会清理旧窗口关联，避免重连后按键仍发往已关闭的窗口。
- **无线激活**　找不到无线调试连接端口时会保留配对，可更换 Wi-Fi 后重试。若 Shizuku 已运行，可直接使用已有授权或点「改用 Shizuku」授权。
- **滚动方向**　在「全局设置 → 输入与触摸板」中关闭「自然滚动」，双指下滑可查看下方内容。开启后内容跟手移动。该偏好同步到 Android 接收端，也适用于 Mac 共享窗口。鼠标滚轮和电脑已处理的滚动沿用原方向。触摸板统一使用优化后的加速曲线，鼠标和触摸板速度仍可分别调整。
- **显示**　调整 Android 应用窗口大小、最小化或关闭窗口时，及时释放不再使用的画面资源。改善部分有线外屏的上下黑边、手机竖屏低分辨率下的明暗闪烁和放大桌面后返回时的顶栏布局。统一网页端电脑鼠标与手机触摸板的光标大小。
- **Android Auto**　打开或返回桌面时会请求全屏。若车机保留系统导航栏，桌面和触控区域会按系统提供的边距避让。仅在安全停车时使用。
- **Ubuntu 与音频**　Ubuntu 设置按系统管理、文件与存储、图形驱动、语言与时区、SSH 分组。改进外屏插拔后的音频输出选择和电池优化提示。Mac 高性能屏幕共享改进了启动和暂停恢复时的音画同步。网络长时间停顿时仍可能短暂断音。
- **诊断**　帧时钟日志中回调和节拍的间隔单位已从误标的微秒（`us`）更正为纳秒（`ns`）。采样数值和渲染节奏不变。

[使用手册](https://github.com/n2ray/xdesx/blob/v1.2.0/MANUAL.zh-CN.md) · [完整改动](https://github.com/n2ray/xdesx/compare/v1.1.2...v1.2.0)

## English

**Save your work before upgrading.** Install `xdesx.apk` over the existing phone app. The desktop session will end. Your app data and Ubuntu environment will be kept. Do not uninstall first. If you use an Android receiver, update `xdesx-receiver.apk` on that device too so it can sync your scrolling preference.

**Local network permission on Android 17 and later** — xdesx requests access when you first use wireless display, Mac screen sharing, local device discovery or Ubuntu SSH over the LAN. If you decline, features that do not need local network access remain available.

### Desktop and phone

- **Launcher and settings** — The top panel, launcher, Control Center, notifications and settings have a new layout. The car, web and receiver icons have been updated. Select a numbered app icon to switch between its windows. A short line marks the active app. Natural scrolling and Remember window layout now use switches even in narrow windows.
- **Widgets and backgrounds** — Right-click the desktop to browse Android widgets by app or search for one. Move, resize or remove widgets on the desktop. They snap to a grid and avoid overlaps. Portrait, landscape and each external display keep separate layouts. Choose the built-in light or dark wallpaper, your own image or a solid color. Check widgets for private information before sharing your screen.
- **Direct touch** — The same desktop gestures work on the phone, Android Auto, external touchscreens and authorized browsers and Android receivers. For receiver touch, update both apps and allow touch in Wireless display for this connection. A dot marks your fingertip while you touch the desktop. The pointer stays hidden until you move the mouse or use the touchpad. Window edges, corners and small desktop buttons are easier to hit. The close button keeps its original target size. The top panel and launcher no longer show redundant tooltips.
- **Phone toolbar** — Controls fit around the camera cutout. Active icons are easier to see in both light and dark modes. The function key strip sits above the touchpad in portrait. In landscape, drag its left handle to move it. Swipe horizontally for more keys.
- **Full-screen apps and browser controls** — The pull-down menu in full-screen apps has been removed. Tap **Exit Fullscreen** on the phone toolbar or press Super + F11 on a physical keyboard connected to the phone to return to a window. On the wireless display page, click the top-center arrow to open the toolbar. Hovering leaves it closed.

### Display, input and connections

- **Keyboard input** — If the on-screen keyboard doesn’t appear when you tap a text field in an Android app, tap **Keyboard** on the phone toolbar to open it. Tap again to hide it. This release improves input focus when switching windows. When a Bluetooth or USB keyboard disconnects, xdesx clears stale window associations so keystrokes won’t go to a closed window on reconnection.
- **Wireless activation** — If the wireless debugging connection port is unavailable, xdesx keeps your pairing. Retry on another Wi-Fi network or authorize a running Shizuku instance. Existing Shizuku access works automatically.
- **Scrolling** — In Settings → Mouse & Trackpad, turn Natural scrolling off to swipe down with two fingers and see content farther down the page. Turn it on to move content with your fingers. This preference syncs to the Android receiver and applies to Mac sharing windows. Mouse wheels and scroll events already processed by the computer keep their direction. The touchpad uses one tuned acceleration curve. Mouse and trackpad speeds remain independent.
- **Displays** — Resizing, minimizing or closing an Android app window now releases unused graphics resources promptly. Reduced black bars on affected wired monitors and flicker in portrait at reduced resolution. Fixed panel layout when returning to a zoomed desktop. The browser pointer stays the same size when switching between a computer mouse and the phone touchpad.
- **Android Auto** — xdesx requests full screen when opening or returning to the desktop. If the car keeps its navigation bar visible, the desktop and touch coordinates follow the insets reported by the host. Use only while safely parked.
- **Ubuntu and audio** — Ubuntu settings now group system management, files and storage, graphics drivers, language and time zone, and SSH. Improved audio routing when connecting or disconnecting a display and clarified battery optimization messages. Mac High Performance screen sharing improves audio and video sync at startup and after resuming playback. Long network stalls can still interrupt audio briefly.
- **Diagnostics** — Frame clock logs now label callback and tick intervals in nanoseconds (`ns`). Earlier logs incorrectly labeled them as microseconds (`us`). The measured values and frame pacing are unchanged.

[Manual](https://github.com/n2ray/xdesx/blob/v1.2.0/MANUAL.md) · [All changes](https://github.com/n2ray/xdesx/compare/v1.1.2...v1.2.0)
