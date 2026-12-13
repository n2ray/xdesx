## xdesx 1.0.0

本版聚焦日常办公、浏览器和视频播放。已安装 rc.10 的用户可以覆盖安装。**重置或删除 Ubuntu 会清空 Linux 主目录，请先把重要文件备份到 Ubuntu 之外。**

- **桌面**改进了全屏窗口、外接显示器切换、输入和音频。Mac 共享桌面改善了带声音播放视频时的拖窗延迟。
- **浏览器与视频**支持 Chrome 和 Firefox 通过 VA-API 使用手机硬件解码。实际解码方式取决于设备、编码格式和浏览器设置。
- **图形**默认使用 Mesa Turnip。支持的骁龙设备可在全局设置的 Linux 页面运行渲染测试，再切换到高通原厂驱动。切换前请保存工作，重启 Ubuntu 后生效。

### 已知限制

- 高通原厂驱动下首次播放视频偶尔掉帧。高负载 WebGL 会增加发热，不同驱动的性能因程序而异。在高通会话里，完全退出 Firefox 后可在桌面终端运行 `xdesx-gpu-run turnip firefox` 单独使用 Turnip。
- 部分 Qt 程序需要自行安装 fcitx5 才能输入中文。Steam 与游戏兼容性留待后续版本验证。
- 容器内浏览器的部分沙箱保护已关闭。使用前请阅读[安全说明](https://github.com/n2ray/xdesx/blob/v1.0.0/docs/security.md)。

## English

This release focuses on everyday desktop work, browsing and video playback. You can install it over rc.10. **Resetting or removing Ubuntu clears your Linux home directory. Back up important files outside Ubuntu first.**

- **Desktop** improves fullscreen windows, external display switching, input and audio. Mac screen sharing reduces window drag latency during video playback with sound.
- **Video** supports hardware decoding in Chrome and Firefox through VA-API. Availability depends on the device, codec and browser settings.
- **Graphics** defaults to Mesa Turnip. On supported Snapdragon devices, run the rendering test under Global Settings → Linux to enable the Qualcomm driver. Save your work and restart Ubuntu to apply the change.

### Known limitations

- Video playback can drop frames at startup on the Qualcomm driver. Heavy WebGL workloads can heat up the phone. Performance varies by application and driver. In a Qualcomm session, quit Firefox completely and run `xdesx-gpu-run turnip firefox` in the desktop terminal to try Turnip for Firefox alone.
- Some Qt applications need a separate fcitx5 installation for Chinese input. Steam and game compatibility testing is planned for a later release.
- Some browser sandbox protections are disabled in the container. Read the [security notes](https://github.com/n2ray/xdesx/blob/v1.0.0/docs/security.md) before use.
