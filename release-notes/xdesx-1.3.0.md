## 简体中文

**开放平台**　Ubuntu 里的 AI Agent 现在可以在后台操作你指定的 Android 应用。应用在看不见的静音屏幕上运行，不抢你的键盘和焦点，你可以照常使用手机或桌面。需要 Android 14 或更高版本、内置 Ubuntu 和无线调试激活，只用 Shizuku 时暂不可用。

- **由你决定**　在「更多 → 开放平台」启用，再把应用加入白名单。默认关闭。Agent 工作时可以从通知里随时停止，你自己打开这个应用时它会退出。
- **`xdesx` 命令**　读取页面、点击、长按、拖动、输入、翻页和截图，也可以等某段文字出现再继续。随附给 Agent 用的 Skill，位于 `/usr/local/share/xdesx/SKILL.md`。
- **Android 和 Linux 协同**　Agent 可以把 Linux 文件交给 Android 应用，把应用原样转到 xdesx 桌面，或在桌面上打开 Linux 文件和应用。你正在使用桌面时，文件会先发通知，点按后才打开。

白名单用来防止误操作，挡不住恶意程序，请只运行你信任的 Agent。一次只能操作一个应用，暂不支持双指缩放等多指手势。

升级前请先保存工作。在手机上用 `xdesx.apk` 覆盖安装，无需卸载或重装 Ubuntu。

[用法](https://github.com/n2ray/xdesx/blob/v1.3.0/MANUAL.zh-CN.md#6-让-agent-操作-android-应用) · [安全说明](https://github.com/n2ray/xdesx/blob/v1.3.0/docs/security.md#开放平台) · [完整改动](https://github.com/n2ray/xdesx/compare/v1.2.1...v1.3.0)

## English

**Open platform** — An AI agent in Ubuntu can now work the Android apps you choose in the background. The app runs on a hidden, muted screen and leaves your keyboard and focus alone while you go on using the phone or the desktop. It needs Android 14 or later, the built-in Ubuntu and activation through wireless debugging. It does not work yet with Shizuku alone.

- **You decide** — Turn it on under **More → Open platform**, then add apps to the list. It is off by default. You can stop an agent from its notification at any time, and it steps back when you open the app yourself.
- **The `xdesx` command** — Read pages, tap, long-press, drag, type, scroll and take pictures, or wait for a text to appear. A skill for agents is included at `/usr/local/share/xdesx/SKILL.md`.
- **Android and Linux together** — An agent can give a Linux file to an Android app, move the app as it is to the xdesx desktop, or open Linux files and apps there. While you are using the desktop, a file is announced in a notification and opens when you tap it.

The list of allowed apps prevents mistakes. It does not stop malicious programs, so run only agents you trust. One app at a time. Gestures with several fingers, such as pinch to zoom, are not supported yet.

Save your work before installing `xdesx.apk` over the existing app on your phone. You can keep your Ubuntu installation.

[How to use it](https://github.com/n2ray/xdesx/blob/v1.3.0/MANUAL.md#6-let-an-agent-work-android-apps) · [Security notes](https://github.com/n2ray/xdesx/blob/v1.3.0/docs/security.md#the-open-platform) · [All changes](https://github.com/n2ray/xdesx/compare/v1.2.1...v1.3.0)
