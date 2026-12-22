# xdesx compatibility notes · 已知问题

Use this page to look up a symptom, the devices tested and a workaround for installed releases. / 按现象查找已验证的解决办法。下面两项均在小米、Adreno 830、HDMI 和 xdesx 内置 Ubuntu 上复测。

## Android host architecture · 主应用支持的处理器架构

The xdesx Android host APK ships native libraries for ARM64 (`arm64-v8a`). ChromeOS on x86_64 is outside the supported host configurations. This limit applies to the host APK, not to the CPU of a computer using the browser receiver.

xdesx 主应用仅提供 ARM64（`arm64-v8a`）原生库，不支持在 x86_64 ChromeOS 上安装运行。通过浏览器接收无线桌面的电脑不受主应用架构限制。

## Ubuntu file chooser does not appear · 点击「打开」没有文件选择框

**Symptom / 现象** — SolidCraft’s **File → Open** opens no dialog. The Ubuntu session bus responds, but the desktop portal reports `No such interface “org.freedesktop.portal.FileChooser”`. On the tested Ubuntu apps r1 installation, the portal was installed and its GTK backend was missing.

**Fix for r1 / 已安装 r1 的处理方法** — Run this in the xdesx Ubuntu terminal. / 在 xdesx 的 Ubuntu 终端安装文件选择服务及 GTK 后端。

```sh
sudo apt install --no-install-recommends xdg-desktop-portal xdg-desktop-portal-gtk
```

If APT cannot locate the packages, run `sudo apt update` and try again. Save your Linux work, then open the X menu and choose **Settings → Ubuntu / Linux → Restart Ubuntu**. The tested SolidCraft session displayed the chooser after restarting Ubuntu. / 如果 APT 找不到包，先运行 `sudo apt update`。保存 Linux 应用里的工作，在桌面左上角 X 菜单中选择「全局设置 → Ubuntu / Linux → 重启 Ubuntu」。实测重启后即可打开文件选择框。

## SolidCraft flickers behind the chooser · 移动鼠标时 SolidCraft 左侧闪花屏

**Symptom / 现象** — With overlapping windows, moving the pointer briefly shows fragments of SolidCraft’s title bar along its left edge. The artifact was captured in the HDMI screen recording. / 窗口重叠时移动鼠标，SolidCraft 左侧短暂闪出破碎的标题栏文字或彩条。

**Workaround / 临时处理** — Save and close SolidCraft, then start it from the Ubuntu terminal with this command. / 保存并关闭 SolidCraft，然后在 Ubuntu 终端运行：

```sh
TU_DEBUG=sysmem solidcraft
```

**Test results / 实测结果** — Replaying the same pointer movement reproduced the corruption with default Vulkan rendering. Two runs with Turnip’s sysmem mode showed no matching damaged frames. Reverting the change reproduced the flicker. The fixed session retained Vulkan, 4× MSAA and GPU tessellation. / 同一鼠标轨迹在默认模式能复现，启用 sysmem 的两轮都未发现相同坏帧，撤回后再次复现。该设置只需用于 SolidCraft。尚未测量大型模型的帧率或功耗差异。

## Report a different result · 反馈其他情况

Include the xdesx and Ubuntu app versions, phone and GPU model, display mode, steps to reproduce, and whether the workaround changed the result. / 请提供 xdesx 及相关 Ubuntu 应用版本、手机和 GPU 型号、显示方式、复现步骤，以及尝试上述方法后的结果。[GitHub Issues](https://github.com/n2ray/xdesx/issues)
