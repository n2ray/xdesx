## xdesx 1.0.2

这次给窗口磨了磨边角，也让桌面少做了些无用功。

- **窗口圆角**　普通窗口使用平滑的抗锯齿圆角，应用内容沿窗框裁切，底部两个角不再露出方边。最大化和全屏时保留直角，用足屏幕空间。
- **桌面操作**　拖动时更及时地显示鼠标位置。应用菜单优先加载看得见的图标，切换窗口、更新任务栏和读取手机通知时减少重复绘制和等待。
- **内置 Ubuntu**　减少启动程序时的重复文件查找，以及暂停视频和音频设备空闲时的后台唤醒。恢复音频输出检查，帮助没有连接到输出设备的音频流找回声音。
- **无线投屏**　发送端根据实际帧率调整视频包的发送间隔，更好地适配 90 Hz 和 120 Hz 屏幕。实际帧率取决于设备、内容和网络。

**升级前请先保存工作，安装会重启桌面。** 在手机上直接覆盖安装 `xdesx.apk`，已有的 Ubuntu 环境会保留。使用无线投屏时，在接收设备上安装 `xdesx-receiver.apk`。本次接收协议未变，有线外屏无需安装接收端。

[使用手册](https://github.com/n2ray/xdesx/blob/v1.0.2/MANUAL.zh-CN.md) · [完整改动](https://github.com/n2ray/xdesx/compare/v1.0.1...v1.0.2)

## English

- **Rounded windows** now have smooth, antialiased edges. App content follows the frame at the bottom corners. Maximized and fullscreen windows keep square corners to use the whole display.
- **Desktop controls** show the latest pointer position during drags. The launcher loads visible icons first, and the panel does less work when switching windows, updating tasks and reading phone notifications.
- **Built-in Ubuntu** performs fewer file lookups when launching apps and wakes less often when video is paused or audio devices are idle. Audio routing checks are back to reconnect streams that have no output.
- **Wireless casting** adjusts video packet timing to the active frame rate on 90 Hz and 120 Hz displays. Actual frame rates depend on the devices, content and network.

**Save your work before updating. The desktop will restart.** Install `xdesx.apk` over the existing phone app to keep your Ubuntu environment. For wireless casting, install `xdesx-receiver.apk` on the receiving device. The receiver protocol is unchanged. Wired displays need no receiver app.

[User manual](https://github.com/n2ray/xdesx/blob/v1.0.2/MANUAL.md) · [Full changelog](https://github.com/n2ray/xdesx/compare/v1.0.1...v1.0.2)
