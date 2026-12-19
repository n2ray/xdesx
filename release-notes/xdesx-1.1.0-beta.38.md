# xdesx 1.1.0-beta.38

## 简体中文

- Ubuntu：安装或重置失败后，不再把没装完的系统当作装好了来启动。下载时断网会等网络恢复后继续。重置前先检查网络和空间，条件不够时不会关掉正在运行的程序。
- 打开桌面后新装或卸载的 Android 应用，启动器里会自动更新，不用重开桌面。
- 通知里的「结束 xdesx」现在有效。去掉了通知里没有作用的启动器按钮。
- 不能调整大小的窗口不再能被最大化或贴边。应用用旧式方法请求关注时，任务栏也会提示。不支持正常关闭的窗口，点关闭会先问是否强制结束。
- 在浏览器或手机输入框里，可以把中文等键盘打不出的文字输入到 Android 应用的窗口。做法是借用剪贴板粘贴，再放回原来的内容，所以系统可能提示「从剪贴板粘贴」。剪贴板里是图片或文件时不会这样做。
- 网页显示：输入服务重启后，画面大小保持正确，也会再次尝试低延迟连接。
- 共享 Mac：声音中断后会自动恢复。网络断开后，画面会在约一分半钟内自动重连，不用重新输入密码。Mac 自己结束会话，或者正在用 H.264 时，不会自动重连。
- 手册、安全说明和官网下载链接已更新。发布前会自动检查窗口管理器和面板。

以上修改还需要实机确认。

## English

- Ubuntu: after a failed install or reset, an unfinished system is no longer started as if it were complete. A download that loses the network continues once it is back. A reset checks the network and free space before it closes your programs.
- Android apps installed or removed while the desktop is open now appear in or leave the launcher without a restart.
- "End xdesx" in the notification works. A launcher button there that did nothing is gone.
- Windows that cannot be resized are no longer maximized or tiled. The taskbar also marks apps that ask for attention in the older way. Closing a window that does not support it asks first whether to force it to end.
- From a browser or the phone's text field, text a keyboard cannot type, such as Chinese, now reaches Android app windows. It is pasted through the clipboard, which then gets its content back, so the system may show a "pasted from clipboard" notice. This is not done while the clipboard holds a picture or file.
- Web display: after the input service restarts, the picture keeps its size, and the low-latency connection is tried again.
- Shared Mac: sound comes back by itself after an interruption. When the network is lost, the session reconnects for about a minute and a half without asking for the password again. It does not when the Mac itself ended the session or while H.264 is in use.
- The manual, security page and the website's download links are up to date. The window manager and panel are now checked before every release build.

These changes still need to be confirmed on a device.
