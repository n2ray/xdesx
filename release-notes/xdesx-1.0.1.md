## xdesx 1.0.1

**手机安装 `xdesx.apk`。** 无线投屏时，请在投影机、电视盒子或另一台 Android 设备上安装 `xdesx-receiver.apk`。建议两端一起更新。升级前请保存工作，直接覆盖安装即可，无需重装 Ubuntu。

- **无线投屏**　新增基于 Moonlight 的 UDP 视频传输和丢包恢复。全屏共享 Mac 桌面时，兼容接收端可以直接解码 Mac 视频，省去手机上的一次解码和重新编码。结束投屏后，桌面回到手机上。
- **声音**　Linux 应用的声音可直接从原始音频送入投屏编码器。Mac 全屏支持 AAC-ELD 音频直通。独立音频 UDP 通道中断时会切到 TCP，确认通道恢复后自动切回。
- **触摸板**　手机上三指移动即可拖动窗口，四指左右滑动切换应用。四指上滑查看本地窗口或打开 Mac 调度中心，下滑显示本地桌面或当前 Mac 应用的所有窗口。

请在可信网络中使用配套接收端。实际帧率和音画同步取决于内容、网络和接收设备，网络波动时声音可能短暂卡顿。[安全说明](https://github.com/n2ray/xdesx/blob/v1.0.1/docs/security.md)

## English

**Install `xdesx.apk` on your phone.** For wireless casting, install `xdesx-receiver.apk` on the Android projector, TV box or other receiving device. Update both apps together. Save your work before updating. You can install over the existing apps and keep your Ubuntu installation.

- **Wireless display** uses Moonlight-based UDP video transport with packet recovery. Compatible receivers can decode fullscreen Mac video directly, saving a decode and encode cycle on the phone. Ending a cast returns the desktop to the phone.
- **Audio** can now flow directly from Linux apps to the casting encoder. Fullscreen Mac sharing supports AAC-ELD passthrough. If the dedicated UDP audio path fails, audio switches to TCP and returns to UDP after a successful probe.
- **Phone touchpad** supports three-finger dragging and four-finger horizontal swipes to switch apps. Swipe up with four fingers for local window previews or Mac Mission Control. Swipe down to show the local desktop or the current Mac app’s windows.

Use the companion receiver on a trusted network. Frame rate and audio sync vary with the content, network and receiver. Network interruptions can cause brief audio glitches. [Security notes](https://github.com/n2ray/xdesx/blob/v1.0.1/docs/security.md)
