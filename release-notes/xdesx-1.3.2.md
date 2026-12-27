## 简体中文

**开放平台操作安卓应用更可靠**
- 搜索：`key enter` 现在在抖音、TikTok 等应用里也能触发搜索。
- 滚动：不写编号的 `scroll` 翻的是屏幕中央或前面面板里的列表，更少误翻到旁边的标签页。
- 点击：只认手指的按钮也能按编号点；被前面页面盖住的控件不再列出。
- 页面变化会用 `gone` 说明消失了多少行。
- 一条命令在等待时，其他命令会排队，不再超时；`status` 和 `apps` 立刻返回。
- 手机熄屏、应用被系统暂停时，会明确返回 `SCREEN_OFF`。

Agent 使用的 xdesx Skill 也已更新，现在可以从 GitHub 安装。

升级前请先保存工作，在手机上用 `xdesx.apk` 覆盖安装，不要先卸载。装好后从手机主屏幕打开一次 xdesx。此次改动在手机端，使用 1.2.0 或更新版本的 Android 接收端无需更新。

[完整改动](https://github.com/n2ray/xdesx/compare/v1.3.1...v1.3.2)

## English

**Working Android apps through the open platform is more reliable**
- Search: `key enter` now starts a search in apps such as Douyin and TikTok too.
- Scrolling: `scroll` without a number moves the list in the middle of the screen or in the panel in front, and turns to a neighbouring tab less often.
- Clicking: buttons that only take a finger can be clicked by number, and controls covered by a page in front are no longer listed.
- `gone` says how many rows have left the page.
- While one command waits, others queue instead of timing out. `status` and `apps` answer at once.
- When the phone's screen is off and the system has paused the app, the answer is a clear `SCREEN_OFF`.

The xdesx skill for agents is updated as well and can now be installed from GitHub.

Save your work, then install `xdesx.apk` over the existing app on your phone. Do not uninstall first. Open xdesx once from the home screen afterwards. This change is on the phone side, so Android receivers running 1.2.0 or later need no update.

[All changes](https://github.com/n2ray/xdesx/compare/v1.3.1...v1.3.2)
