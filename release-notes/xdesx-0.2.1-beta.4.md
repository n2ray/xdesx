## Fixes

- 64-bit Windows games under Proton could exit a few seconds after their window appeared (seen with Escape from Duckov). A signal that arrived while Burrow was emulating a system call reached the program with Burrow's own position instead of the program's, which Wine on ARM64 cannot resume from. Such signals are now delivered where the program made the call. 32-bit games were not affected.
- Absolute symbolic links inside the Ubuntu home directory did not resolve. The `~/xdesx` shortcut to shared files was dead, and Proton could not create a Wine prefix in Steam's default library, so each game needed its own launcher.
- Steam's own Proton (ARM64) could not start. Wine could not load its DLLs (“failed to set protection … noexec filesystem?”), because Android refuses apps to run code they wrote into a mapped file; and the Steam Linux Runtime every Proton game starts in failed with “bwrap: Creating new namespace failed”. Burrow now handles both.
- `ls /bin`, and opening any symbolic link to a directory as a directory, failed with “Not a directory”.
- `tar` in Ubuntu 26.04 failed with “Cannot stat: Function not implemented” when archiving a file by a path with a directory in it.

Upgrade over 0.2.0; the Ubuntu installation is kept. On beta 2, Escape from Duckov, Townscaper and Counter-Strike 1.6 start from Steam with DroidDeck-Proton and Steam's default prefixes. Steam's own Proton came with beta 3; beta 4 fixes the X display missing in the Runtime's container and a crash of 64-bit games that remained with Valve's Wine.

## 修复

- Proton 下的 64 位 Windows 游戏可能在窗口出现几秒后退出（见于《逃离鸭科夫》）。Burrow 模拟系统调用期间到达的信号，交给程序时带的是 Burrow 自己的位置，ARM64 上的 Wine 无法从这里恢复。现在这类信号会在程序发起调用的位置送达。32 位游戏不受影响。
- Ubuntu 主目录里的绝对路径符号链接无法解析。通往共享文件的 `~/xdesx` 快捷方式因此失效，Proton 也无法在 Steam 默认库里新建 Wine 前缀，所以每个游戏都得配专用启动器。
- Steam 自带的 Proton（ARM64）无法启动。Wine 载入不了自己的 DLL（“failed to set protection … noexec filesystem?”），因为 Android 不允许应用执行写入过的文件映射；而每个 Proton 游戏所在的 Steam Linux Runtime 报“bwrap: Creating new namespace failed”。Burrow 现在两处都能处理。
- `ls /bin` 以及把指向目录的符号链接当目录打开，会报“Not a directory”。
- Ubuntu 26.04 的 `tar` 按带目录的路径打包文件时报“Cannot stat: Function not implemented”。

从 0.2.0 覆盖升级即可，Ubuntu 安装会保留。beta 2 上《逃离鸭科夫》、Townscaper 和 CS 1.6 已能用 DroidDeck-Proton 和 Steam 默认前缀从 Steam 启动。beta 3 加入了对 Steam 自带 Proton 的支持；beta 4 修复运行时容器里缺少 X 显示，以及 Valve 的 Wine 下 64 位游戏仍会出现的崩溃。
