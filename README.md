# xdesx

**Bring Android apps, Ubuntu software and Mac Screen Sharing together on one desktop.**

Run a desktop browser on your phone next to an Android chat window. Connect to a Mac on your local network when you need it. Unplug the monitor and keep working on the phone screen.

[Website](https://xdesx.app/en/) · [Download for Android](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [Download receiver](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) · [User manual](MANUAL.md) · [Release notes](https://github.com/n2ray/xdesx/releases/latest) · [简体中文](README.zh-CN.md)

![Android Calculator beside an Ubuntu terminal on the xdesx phone desktop](docs/img/xdesx-desktop.png)

## What it can do

| Environment | Where apps run | Usage |
| --- | --- | --- |
| Android | On your phone | Open chat, email and other apps in windows or fullscreen |
| Ubuntu | On your phone, in the built-in Ubuntu environment | Install desktop browsers, office suites and developer tools with APT |
| Mac | On your Mac | Requires High Performance Screen Sharing (Apple silicon, macOS 14 or later). Control the Mac over the local network with sound, keyboard and mouse input |

- **Display** The built-in screen, a wired external display, a compatible wireless receiver, or a browser on an iPad or computer. Each screen remembers its own resolution, scaling, and frame rate cap.
- **Input** Connect a keyboard and mouse, or use the phone as a touchpad and keyboard. A browser showing the desktop can also work it, once you allow that on the phone. Text can be copied and pasted between Android and Linux.
- **Audio and video** Linux apps can use the phone's microphone and camera. Chrome, Firefox, and others can use the hardware decoder through VA-API.

## Quick start

**Requires an ARM64 phone running Android 11 or later.** No root required. Your phone needs video output for a wired monitor.

1. Install the APK. Pair via wireless debugging or use Shizuku to let xdesx send input to other apps. Reactivate after restarting the phone.
2. Connect a monitor or tap **More → Use desktop on phone**.
3. For Linux apps, install Ubuntu under **Settings → Ubuntu / Linux**.

**HyperOS** Enable **USB debugging (Security settings)** when prompted. Adding xdesx to Game Turbo can reduce video stutter caused by CPU throttling.

## Limitations and security

- **Back up first.** Resetting or deleting Ubuntu erases the Linux home directory. Back up important files outside Ubuntu.
- **Install only trusted software.** Ubuntu programs share the same Android UID, X11 display, and clipboard. Some sandbox protections in Chromium and Firefox are disabled. [Security and privacy](docs/security.md)
- **The wireless receiver and the browser display are not encrypted.** The browser display has no pairing code either. Use them on your own network and turn them off when you are done.
- **Hardware support varies.** GPU acceleration targets Snapdragon devices with Adreno graphics. Decoding depends on the device, codec and app. Video may drop frames at startup on the Qualcomm driver. Heavy WebGL workloads can heat up the phone.
- Some Qt apps need fcitx5 for Chinese input. Steam and games are outside the 1.0 test scope.

## How it works

```mermaid
flowchart TD
    A["Android apps"] -->|Virtual displays| X["xdesx desktop · X11 / xdesx-wm / xdesx-panel"]
    U["Ubuntu apps · Burrow"] -->|X11| X
    M["Mac on LAN"] -->|Screen Sharing| X
    X --> P["Phone screen"]
    X --> D["Wired display"]
    X --> R["Wireless receiver"]
```

| Component | Implementation |
| --- | --- |
| Desktop | A built-in X server, its own window manager xdesx-wm, and the standalone xdesx-panel |
| Linux | [Burrow](https://github.com/n2ray/burrow) provides system call compatibility via seccomp trap. Ubuntu shares the kernel with Android, with no ptrace needed |
| Graphics | Mesa Zink translates OpenGL to Vulkan. Turnip is used by default. On compatible devices, the Qualcomm vendor driver can be used via [libhybris and WSI](linux/vendor-wsi/README.md) |
| Audio and video | PipeWire handles audio. The [VA-API bridge layer](linux/hwvideo/README.md) hands video decoding to Android MediaCodec |

<details>
<summary>How to choose Turnip for a single program</summary>

After passing the render test under "Settings → Ubuntu / Linux", you can switch to the Qualcomm vendor driver. Save your work first, then restart Ubuntu.

In a vendor-driver session, fully quit Firefox, then run the following command in the desktop terminal to launch it with Turnip alone. Other programs continue to use the vendor driver.

```sh
xdesx-gpu-run turnip firefox
```

</details>

## Credits and license

xdesx shares its origins with [XDesk](https://github.com/n2ray/xdesk) and is released independently. The xdesx team develops Burrow, integrates desktop windows and displays, and maintains the panel plugins and graphics, media and input bridges.

We thank the developers and maintainers of these projects.

- **Desktop and system** Termux:X11, Termux Packages, X.Org, Xfce, Ubuntu, Debian
- **Graphics and audio/video** Mesa, Arm Vulkan WSI Layer, libhybris, termux-va, PipeWire
- **Android and input** AOSP, Shizuku, libadb-android, scrcpy, libinput
- **Mac sharing** The control records and keyboard/mouse message formats come from rootshell-vnc (MIT). [Implementation and provenance](docs/mac-share-provenance.md)

[GPL-3.0-only](LICENSE) · [Third-party license notices](lorie-app/src/main/assets/licenses) · [Documentation](docs/README.md) · [Known issues](COMPATIBILITY.md) · [Submit feedback](https://github.com/n2ray/xdesx/issues)

When reporting, please include your phone model, Android version, how the display is connected, and steps to reproduce.
