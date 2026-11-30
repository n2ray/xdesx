## Ubuntu 应用现在可以打开文件选择器

修复了 SolidCraft 等使用 XDG Desktop Portal 的 Ubuntu 应用点击「打开文件」后没有反应的问题。覆盖安装后，首次启动 Ubuntu 图形会话时，xdesx 会通过 apt 补齐缺少的 GTK 文件选择器。首次补装需要联网，已有 Ubuntu 和文件可以继续使用。

- **SolidCraft** 修复了在已测试的小米 Adreno 830 上，文件选择器覆盖建模窗口时移动鼠标引发的局部花屏。保留 Vulkan 硬件加速。
- **窗口全屏** 右键顶部面板的应用块即可选择「全屏」。使用自绘标题栏的 Ubuntu 应用也有了统一入口。
- **Ubuntu 会话通知** 手机通知栏使用 xdesx 的名称和图标，运行内置 X 服务时隐藏上游 Termux:X11 的选项通知。

下载附件 **xdesx.apk** 可覆盖升级 0.1.0 和 0.1.1 beta。只装 xdesx 即可使用，Ubuntu 核心在首次使用 Linux 应用时下载。

## English

Ubuntu apps that use XDG Desktop Portal, including SolidCraft, can now open file dialogs. On the first Ubuntu graphical session after updating, xdesx installs any missing portal packages via apt. This requires network access only if the packages are missing. Existing Ubuntu installations and files are kept.

This release also fixes SolidCraft flicker observed on a Xiaomi with Adreno 830 while keeping Vulkan acceleration, adds a **Fullscreen** action to the top panel’s app context menu, and shows xdesx-branded Ubuntu session notifications.

Install **xdesx.apk** to upgrade in place. xdesx runs independently of XDesk and Termux. Ubuntu is downloaded when you first use Linux apps.

[源码 / Source](https://github.com/n2ray/xdesk/commit/a20cbdea426fa537a1973d56dd1a68d3410e3452)
