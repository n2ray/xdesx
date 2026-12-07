## 手机桌面与 Ubuntu

- **桌面重连**：ADB 重启后返回 xdesx，手机会重新连接桌面辅助进程、重建显示，并接回仍在运行的 Ubuntu 会话。已打开的 Ubuntu 窗口会保留，恢复后可继续点击和输入。
- **U 盘热插拔**：启用手机存储访问权限后，Android 已挂载的 U 盘会出现在 Thunar 的「可移动存储」和 Ubuntu 的 `/mnt/usb` 中。插入或安全卸载后，正在运行的 Ubuntu 应用和 SSH 会话都能看到变化。
- **卷名显示**：Thunar 使用 Android 提供的卷标或设备名称，无卷标的盘也容易辨认。重名时会区分设备；原有的 `/mnt/usb/<UUID>` 路径仍可用于脚本和书签。
- **应用启动器**：从桌面打开 Ubuntu 应用时，启动器直接向现有会话发送请求，省去一次可能被外部存储拖慢的目录查询。Thunar 也跳过了在这一环境中无法连接的 UDisks 卷监视器。

## Ubuntu 图形驱动

Ubuntu 默认使用 Mesa Turnip。在 Android 11 及以上、提供 KGSL 和可读取的高通 Vulkan 驱动的设备上，可到「全局设置 → Linux」运行渲染测试。测试会在独立进程中绘制红绿画面，并在调整窗口大小后再次核对像素。通过后可选择高通原厂驱动。通过结果与 Android 系统构建和 GPU 运行库版本绑定。已在小米 15 Ultra（Adreno 830、Android 16）验证。[PR #2](https://github.com/n2ray/xdesx/pull/2)

## Phone desktop and Ubuntu

- **Desktop reconnection.** Return to xdesx after ADB restarts and the phone rebuilds its display and reconnects to the running Ubuntu session. Open Ubuntu windows remain available for input.
- **Hot-plug removable storage.** With phone storage access enabled, drives mounted by Android appear under **Removable storage** in Thunar and at `/mnt/usb` in Ubuntu. Running apps and SSH sessions see insertions and safe removals.
- **Drive names.** Thunar shows the volume label or device name supplied by Android and distinguishes drives that share a name. Existing `/mnt/usb/<UUID>` paths continue to work in scripts and bookmarks.
- **App launcher.** Opening an Ubuntu app from the desktop now skips an external storage directory lookup that could delay the launch request. Thunar also skips the unavailable UDisks volume monitor.

## Ubuntu graphics drivers

Ubuntu defaults to Mesa Turnip. On Android 11 or later, devices with KGSL and a readable Qualcomm Vulkan driver can run a rendering test from **Global Settings → Linux**. A separate process presents red and green frames and verifies their pixels before and after a window resize. Passing unlocks the Qualcomm driver for the current Android build and GPU runtime bundle. Verified on the Xiaomi 15 Ultra with Adreno 830 and Android 16. [PR #2](https://github.com/n2ray/xdesx/pull/2)
