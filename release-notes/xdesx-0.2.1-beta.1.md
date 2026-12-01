## Fixes

- 64-bit Windows games under Proton could exit a few seconds after their window appeared (seen with Escape from Duckov). A signal that arrived while Burrow was emulating a system call reached the program with Burrow's own position instead of the program's, which Wine on ARM64 cannot resume from. Such signals are now delivered where the program made the call. 32-bit games were not affected.
- `tar` in Ubuntu 26.04 failed with “Cannot stat: Function not implemented” when archiving a file by a path with a directory in it.

Upgrade over 0.2.0; the Ubuntu installation is kept. This beta has not yet been verified with a game on a phone.

## 修复

- Proton 下的 64 位 Windows 游戏可能在窗口出现几秒后退出（见于《逃离鸭科夫》）。Burrow 模拟系统调用期间到达的信号，交给程序时带的是 Burrow 自己的位置，ARM64 上的 Wine 无法从这里恢复。现在这类信号会在程序发起调用的位置送达。32 位游戏不受影响。
- Ubuntu 26.04 的 `tar` 按带目录的路径打包文件时报“Cannot stat: Function not implemented”。

从 0.2.0 覆盖升级即可，Ubuntu 安装会保留。本测试版尚未在手机上用游戏实测。
