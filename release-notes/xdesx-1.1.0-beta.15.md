# xdesx 1.1.0-beta.15

## 简体中文

- 减少外屏合成的工作量。承载桌面的 Android 窗口不再盖在画面上逐帧混合，最大化或贴靠的窗口会标记为不透明，被它挡住的图层可以跳过。Mac 共享窗口也去掉了同样的多余一层。对流畅度和耗电的实际影响仍需实机测量。
- 新桌面中，没有指定位置的新窗口会在屏幕中央打开，后续窗口依次错开，不再全部叠在左上角。已记住的窗口布局不变。
- 新桌面支持窗口置顶，Linux 版 Chrome 的画中画等窗口会保持在其他窗口上方。也可以右键点击任务栏中的窗口，在「更多窗口操作」里设置。
- 新增「显示桌面」：按 Super + D，或右键点击任务栏中的窗口。再执行一次恢复原来的窗口，之前已最小化的窗口保持不变。
- 移除 beta.14 的 GPU 性能提示对照选项，实测没有改善慢帧。

默认仍为兼容桌面。外接键盘登录、外屏反复插拔和长时间稳定性仍需设备验收。

## English

- Less composition work on external displays. The Android window that hosts the desktop is no longer blended over the picture on every frame. Maximized and tiled windows are marked opaque, so layers behind them can be skipped. Mac sharing windows lose the same redundant layer. The effect on smoothness and power still needs measuring on a device.
- In the new desktop, a window that asks for no position opens in the middle of the screen and the next ones step aside. They no longer pile up in the top-left corner. Remembered layouts are unchanged.
- The new desktop can keep windows on top, so picture-in-picture from Chrome for Linux stays above other windows. You can also set it under "More window actions" in the taskbar's context menu.
- Show desktop: press Super + D or right-click a window in the taskbar. Do it again to bring the same windows back. Windows you had minimized before stay minimized.
- The GPU performance hint trial from beta.14 is gone. Measurements showed no improvement in slow frames.

The compatible desktop remains the default. External keyboard sign-in, repeated display reconnection and long-run stability still need hardware validation.
