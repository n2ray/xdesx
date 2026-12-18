# xdesx 1.1.0-beta.36

## 简体中文

- 网页显示：从 iPad 主屏幕的图标打开后，第一次点画面就进入全屏，状态栏不再盖在桌面上。只做一次，退出后不会再强制进入。
- 修复：桌面静止时重新连接，画面会一直黑到桌面有变化。现在约半秒内就发出画面。安卓接收器断线重连时也一样。
- 修复：同一个浏览器重新打开网页时，可能显示「手机正在投屏给……」，要等好几秒。现在立刻接管，桌面换成新的大小。iPad 的 Chrome 输入网址时会先加载一次网页，最容易碰到。
- 修复：iPad 的 Chrome 只占一个窗口时，全屏后的桌面比例按整个屏幕计算。
- 手机日志记录每次网页连接的浏览器、大小和结果。`/?debug` 的统计里增加窗口和屏幕的大小。

以上修改还需要实机确认。

## English

- Show in a browser: opened from its icon on an iPad's home screen, the first tap on the picture makes the page full screen, so the status bar no longer lies over the desktop. This happens once; after you leave full screen it is not forced again.
- Fixed: after connecting again while nothing moved on the desktop, the picture stayed black until something did. It now comes within about half a second, for xdesx Receiver too.
- Fixed: opening the page again in the same browser could show "The phone is streaming to …" for several seconds. The new page now takes over at once, and the desktop takes its size. Chrome on an iPad loads the page once while its address is typed, so it met this most.
- Fixed: with Chrome on an iPad in a window of its own, the desktop in full screen was shaped for the whole screen.
- The phone's log has the browser, size and result of every web connection. The `/?debug` statistics include the sizes of the window and the screen.

These changes still need to be confirmed on a device.
