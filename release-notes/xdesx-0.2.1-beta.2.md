## Fixes

- 64-bit Windows games under Proton could exit a few seconds after their window appeared (seen with Escape from Duckov). A signal that arrived while Burrow was emulating a system call reached the program with Burrow's own position instead of the program's, which Wine on ARM64 cannot resume from. Such signals are now delivered where the program made the call. 32-bit games were not affected.
- Absolute symbolic links inside the Ubuntu home directory did not resolve. The `~/xdesx` shortcut to shared files was dead, and Proton could not create a Wine prefix in Steam's default library, so each game needed its own launcher.
- `tar` in Ubuntu 26.04 failed with “Cannot stat: Function not implemented” when archiving a file by a path with a directory in it.

Upgrade over 0.2.0; the Ubuntu installation is kept. Escape from Duckov reached its main menu in three of three launches on beta 1; the home directory fix is new in beta 2 and not yet verified on a phone.

## 修复

- Proton 下的 64 位 Windows 游戏可能在窗口出现几秒后退出（见于《逃离鸭科夫》）。Burrow 模拟系统调用期间到达的信号，交给程序时带的是 Burrow 自己的位置，ARM64 上的 Wine 无法从这里恢复。现在这类信号会在程序发起调用的位置送达。32 位游戏不受影响。
- Ubuntu 主目录里的绝对路径符号链接无法解析。通往共享文件的 `~/xdesx` 快捷方式因此失效，Proton 也无法在 Steam 默认库里新建 Wine 前缀，所以每个游戏都得配专用启动器。
- Ubuntu 26.04 的 `tar` 按带目录的路径打包文件时报“Cannot stat: Function not implemented”。

从 0.2.0 覆盖升级即可，Ubuntu 安装会保留。beta 1 上《逃离鸭科夫》三次启动均进入主菜单；主目录符号链接的修复是 beta 2 新增的，尚未在手机上实测。
