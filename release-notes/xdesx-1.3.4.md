## 简体中文

**Linux 桌面**
- 在支持 120 Hz 的主屏上，桌面会根据画面变化调整缓冲和刷新节奏，改善切窗、拖动和静止后第一次按键的响应。
- 启动时检测 GPU 和驱动是否支持窗口复制加速，复用通过的检测结果。检测失败时自动回退。如遇显示异常，在「更多 → 屏幕设置与恢复 → 桌面图形」关闭「高刷新率」，重新启动桌面即可恢复兼容模式。「连续按键时短暂提高刷新率」默认关闭。
- 内置 Ubuntu 查询文件信息和打开只读文件时，减少对同一路径的重复查找。

**Mac 屏幕共享**
- 在手机「更多 → 屏幕设置与恢复」下方的「Mac 屏幕共享实验」中，可开启「自适应音频与低延迟输入」。音频解码和播放分开处理，缓冲随网络抖动调整。此选项默认关闭，重新连接后生效。持续操作时声音仍可能滞后，如遇断音或不同步，请关闭后重连。
- 支持直接全屏打开 Mac，也可分别向安卓窗口和 Mac 虚拟屏请求 120 Hz。实际帧率取决于发送端，Mac 仍可能只发送 60 FPS。

**开放平台**
- 官方 Skill 和应用内说明补充了 SSH 用户要求。请用内置 Ubuntu 桌面用户 `xdesk` 运行命令。若以 `root` 登录后遇到 `ANDROID_OFFLINE`，先用 `su - xdesk -c 'xdesx status'` 确认连接。

先保存工作，再用 `xdesx.apk` 覆盖安装，无需卸载。当前桌面会话将结束，应用数据和 Ubuntu 环境会保留。安装后从手机主屏幕打开一次 xdesx。Android 接收端已是 1.2.0 或更新版本时无需更新。

[完整改动](https://github.com/n2ray/xdesx/compare/v1.3.3...v1.3.4)

## English

**Linux desktop**
- On 120 Hz primary displays, the desktop adapts buffering and frame pacing to screen activity for smoother window switching and dragging, and quicker response to the first key after idle.
- At startup, xdesx checks whether the GPU and driver can accelerate window copies. It reuses successful checks and falls back if a check fails. For display problems, turn off **High refresh rate** under **More → Display & recovery → Desktop graphics** and restart the desktop. **Boost refresh rate while typing** is off by default.
- Built-in Ubuntu avoids redundant path lookups when reading file metadata and opening eligible files for reading.

**Mac screen sharing**
- On the phone, scroll down in **More → Display & recovery** to **Mac screen sharing experiments**. **Adaptive audio and low-latency input** separates audio decoding from playback and adjusts buffering to network jitter. It is off by default. Reconnect to apply changes. Audio may still lag during sustained input. If it breaks up or falls out of sync, turn the option off and reconnect.
- Open the Mac directly in fullscreen or request 120 Hz independently for the Android window and the Mac virtual display. The Mac may still send only 60 fps.

**Open platform**
- The official skill and in-app guide now explain which SSH account to use. Use the built-in Ubuntu desktop account, `xdesk`. If you see `ANDROID_OFFLINE` as `root`, try `su - xdesk -c 'xdesx status'` first.

Save your work, then install `xdesx.apk` over the existing app. The current desktop session ends. Your data and Ubuntu installation stay in place. Open xdesx once from the home screen afterwards. Android receivers running 1.2.0 or later need no update.

[All changes](https://github.com/n2ray/xdesx/compare/v1.3.3...v1.3.4)
