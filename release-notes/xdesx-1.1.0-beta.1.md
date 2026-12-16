## xdesx 1.1.0-beta.1

基于 1.0.3 的桌面试用版。默认启动方式和 Ubuntu 运行环境保持不变。

- **试用一次新桌面**　在「设置 → 关于与诊断」打开「下次启动试用新窗口管理器」。保存工作、退出桌面后重新打开。可以在退出前关闭开关来取消试用。试用结束后再启动，默认回到原桌面。
- **窗口管理**　xdesx 接管窗口聚焦、层级、最小化、最大化、全屏、移动和缩放。普通窗口和弹出菜单拥有独立图像，仍由 XRender 合成到桌面。窗口边框、快捷键和多屏切换尚不完整。
- **测试 Android 图层**　进入试用桌面后回到「关于与诊断」，点击「测试 Android 图层」。观察左上方的蓝色和绿色窗口，以及叠在上面的半透明琥珀色弹窗。三个图层的白色角标应在左上角。动画结束时，图层应全部消失。测试期间请暂停操作。
- **测试范围**　只有诊断图形直接使用 Android 图层。按钮显示完成后，仍需目视确认颜色、方向和遮挡关系。当前版本不提供性能结论。

安装更新或退出桌面会关闭正在运行的窗口，请先保存工作。试用桌面启动握手失败会自动尝试原桌面。如果试用中途出现问题，退出后重新打开桌面即可。无需清空 Ubuntu 数据。

## English

This desktop beta builds on 1.0.3. The usual desktop and Ubuntu runtime remain the default.

- In Settings → About & Diagnostics, enable the one-time window manager trial. Save your work, exit the desktop and open it again. Turn the switch off before exiting to cancel. The following start uses the usual desktop.
- xdesx manages focus, stacking, minimize, maximize, full screen, move and resize. XRender composites individual window and popup images. Window borders, shortcuts and display migration are still incomplete.
- During the trial, use the Android layer test in About & Diagnostics. Look for blue and green windows under a translucent amber popup, each with a white mark in its upper left corner. Wait until all three disappear before resuming work.
- Only the diagnostic patterns use direct Android layers. Check colors, orientation and stacking visually even when the test reports completion. This test does not measure performance.

Save your work before updating or ending a desktop. The session tries the normal manager if the startup handshake fails. If the trial encounters a problem later, exit and reopen the desktop. Keep your Ubuntu data.
