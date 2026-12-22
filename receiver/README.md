# Wireless display for xdesx · xdesx 无线接收器

[Phone manual](../MANUAL.md) · [手机端手册](../MANUAL.zh-CN.md) · [Download receiver APK / 下载接收端](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk)

## 中文

**手机运行 xdesx，另一台 Android 设备显示桌面。** 有线外屏和无线投屏使用同一个桌面。接收器负责接收画面和声音，也可以把键鼠和触控操作传回手机。连接 Mac 共享桌面或使用有线显示器时，无需安装接收器。

1. 在支持 Android 5.0 或更高版本的投影仪、电视盒子、平板或另一部手机上安装 `xdesx-receiver.apk`。启动器里显示的名称是 **XDesk 接收器**。保持它在前台。在 Android 17 及以上版本，点「允许访问」并授权访问本地网络。拒绝后可以重试，系统不再弹窗时点「打开权限设置」。
2. 两台设备连入同一可信网络。手机安装 [xdesx.apk](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk)，完成激活，选择「更多 → 无线显示」，在「附近的接收器」里选它。
3. 选择接收器，或点「输入地址」填写接收器画面上的地址。首次连接时，把接收器显示的 **4 位配对码**填在手机的 xdesx 里。
4. 在手机上打开「更多 → 无线显示」，点「断开」可停止投屏。也可以退出接收器。要换手机、清除配对或调整反向控制，长按接收器待机画面，或用遥控器按菜单键、长按确认键。

配对只用于识别设备。请勿在不可信的网络上传输桌面。找不到设备时，先确认网络允许设备互访。升级时建议两端一起更新。

## English

Install `xdesx-receiver.apk` on an Android 5.0+ projector, TV box, tablet or second phone. **XDesk Receiver** is its launcher name. The sending phone runs [xdesx.apk](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk). A wired monitor and Mac Screen Sharing need no receiver.

1. Keep the receiver open. On Android 17 or newer, select **Allow access** and grant local network access. If Android stops prompting after a denial, select **Open permission settings**. Join both devices to the same trusted network.
2. On the activated phone, choose **More → Wireless display**. Select the device under **Nearby receivers** or enter the address on its idle screen.
3. Enter the receiver's **four-digit code** in xdesx on the phone. Paired phones can reconnect without a code.
4. Stop casting from the same phone menu or leave the receiver. To forget paired phones, rename the receiver or change input control, long-press its idle screen, press Menu or hold OK on the remote.

The receiver streams the same desktop as a wired display, with sound and optional return input. Pairing alone does not protect the stream from network observers. Check for network isolation if discovery fails. Update both apps together.

[Transport and interoperability notes](PROTOCOL.md) · [Security and privacy](../docs/security.md)
