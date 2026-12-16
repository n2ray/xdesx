## xdesx 1.1.0-beta.2

这次试用把真实 Linux 窗口交给 Android 分层显示。常规启动仍使用 xfwm4。

- 打开「全局设置 → 关于与诊断」，打开「下次启动试用新窗口管理器」。保存工作，从桌面菜单退出并重新打开。进入手机桌面或有线外屏后，在同一页面确认「已启用 Android 独立窗口」。如果屏幕还未就绪，可点「启用 Android 独立窗口」重试。
- 打开终端和浏览器，检查遮挡、菜单、光标、移动、缩放和切换。窗口内容没有变化时，移动窗口可以复用原图。Android 确认接管后，X11 桌面只保留背景。
- 可随时在试用会话中「切换到 XRender」，保留应用窗口。要运行彩色测试图形，先切换到 XRender。退出桌面后下一次启动自动使用 xfwm4。
- 缩放、软键盘遮挡、显示重建或图层资源不足可能触发回退。收起软键盘、恢复默认缩放后可手动重试。独立窗口使用 Android 缩放，画面细节可能与原桌面的 FSR 设置不同。
- 试用版尚未完成外屏、投屏和混合办公验收。暂时没有功耗或帧率提升的实测结论。

## English

The one-session trial can now present Linux windows as separate Android layers. Normal starts keep xfwm4.

Save your work, enable “Try the new window manager on next start” in Settings → About & Diagnostics, exit the desktop and open it again. Look for “Android window layers are active” on the same page. If the screen was unavailable during startup, choose “Enable individual Android window layers”.

Open a terminal and a browser together. Check stacking, menus, pointer placement, moving and resizing. Static window moves can reuse the previous image. After Android accepts the stack, the X overlay draws only the wallpaper.

“Switch to XRender” keeps applications open and also makes the diagnostic test available. Changes to the display, zoom, keyboard or resource budget may trigger this fallback automatically. Hide the keyboard and reset zoom before retrying. Android scales individual layers, so sharpness may differ from the FSR desktop. The next desktop session uses xfwm4 again.

External display, casting, mixed workloads and power consumption still need device validation.
