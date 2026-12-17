# xdesx 1.1.0-beta.16

## 简体中文

以下改动用于新桌面。

- Alt + Tab 按最近使用的顺序切换，并显示窗口列表。松开 Alt 才会切换过去，经过的窗口不会被抬起，最小化的窗口也不会被还原。按 Esc 取消，也可以用鼠标点选。
- 窗口可以贴靠到四角，各占四分之一屏。拖到屏幕边缘靠近角落的位置，或者先按 Super + ← / → 贴靠半屏，再按 ↑ 或 ↓。任务栏中窗口的右键菜单新增「贴靠」。
- 拖动窗口到屏幕边缘时，会先用边框显示松手后的位置。
- 拖动窗口时，边框靠近屏幕边缘会自动对齐。
- 按住 Alt，用左键可以从窗口内任意位置拖动窗口，用右键拖动调整大小。Android 应用窗口、Mac 共享窗口和全屏应用除外，它们仍会收到这些点击。
- 右键点击标题栏，或按 Alt + 空格，打开窗口菜单。Alt + F1 打开启动器。
- Linux 应用启动较慢时，如果你已经在别的窗口里继续打字或点击，它会在后面打开，并在任务栏提示。部分应用不提供所需的时间信息，仍会直接切到前面。
- 从启动器打开应用后，任务栏会显示“正在启动”，直到窗口出现。
- 同一应用有多个窗口时，任务栏右键菜单可以全部关闭。
- 桌面繁忙时拖动窗口，会直接跳到最新位置，不再逐步追赶。
- 在后台打开的窗口不再抢走键盘焦点，前提是应用声明了不需要焦点。这些窗口和请求关注的窗口会在任务栏加下划线提示，切换过去后消失。
- 关闭窗口后，如果应用 5 秒仍没有响应，会询问继续等待还是强制结束。强制结束会关闭该应用的所有窗口。不支持响应检测的应用不会出现这个提示。

Super + ↓ 的行为有变化：窗口贴靠在半屏时，现在会移到下方的角落，再按一次才还原。

默认仍为兼容桌面。外接键盘登录、外屏反复插拔和长时间稳定性仍需设备验收。

## English

These changes apply to the new desktop.

- Alt + Tab switches windows in most recently used order and shows a list. Nothing changes until you release Alt: windows you pass over are not raised, and minimized ones stay minimized. Press Esc to cancel, or click a window in the list.
- Windows can tile to a quarter of the screen. Drag to a screen edge near a corner, or press Super + ← or → for a half and then ↑ or ↓. The taskbar's context menu has a new "Tile" submenu.
- When you drag a window to a screen edge, an outline shows where it will go.
- A window you drag near a screen edge lines up with it.
- Hold Alt and drag with the left button to move a window from anywhere inside it, or with the right button to resize it. Android app windows, Mac sharing windows and fullscreen apps are excluded and still receive these clicks.
- Right-click a title bar or press Alt + Space for the window menu. Alt + F1 opens the launcher.
- If a Linux app is slow to open and you have gone on typing or clicking in another window, it opens behind that window and is marked in the taskbar. Some apps do not provide the time this needs and still come to the front.
- After you open an app from the launcher, the taskbar says so until its window appears.
- When an app has several windows, its taskbar menu can close all of them.
- Dragging a window while the desktop is busy goes straight to the latest position instead of catching up step by step.
- Windows opened in the background no longer take the keyboard focus, provided the app says it does not want it. The taskbar underlines these windows, and any that ask for attention, until you switch to them.
- If an app does not respond within 5 seconds after you close a window, you can keep waiting or force it to quit. Force quitting closes all windows of that app. Apps that cannot be checked for a response do not show this prompt.

Super + ↓ works differently for windows tiled to a half: it now moves them to the bottom corner. Press it again to restore them.

The compatible desktop remains the default. External keyboard sign-in, repeated display reconnection and long-run stability still need hardware validation.
