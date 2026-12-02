## Fixes

- 64-bit Windows games under Proton could exit a few seconds after their window appeared (seen with Escape from Duckov). A signal that arrived while Burrow was emulating a system call reached the program with Burrow's own position instead of the program's, which Wine on ARM64 cannot resume from. Such signals are now delivered where the program made the call. 32-bit games were not affected.
- Absolute symbolic links inside the Ubuntu home directory did not resolve. The `~/xdesx` shortcut to shared files was dead, and Proton could not create a Wine prefix in Steam's default library, so each game needed its own launcher.
- Steam's own Proton (ARM64) could not start. Wine could not load its DLLs (“failed to set protection … noexec filesystem?”), because Android refuses apps to run code they wrote into a mapped file; and the Steam Linux Runtime every Proton game starts in failed with “bwrap: Creating new namespace failed”. Burrow now handles both.
- `ls /bin`, and opening any symbolic link to a directory as a directory, failed with “Not a directory”.
- Qualcomm's Vulkan driver is available inside sandboxes that build a root of their own (the Steam Runtime every Proton game runs in, Flatpak): its bundle and the Android directories it loads from stay visible there.
- Games on Qualcomm's Vulkan driver could show a black screen (seen with Escape from Duckov under Proton). The driver fails to compile a shader that inserts a bit field into a constant; such shaders are now rewritten to an equivalent form before they reach it.
- `tar` in Ubuntu 26.04 failed with “Cannot stat: Function not implemented” when archiving a file by a path with a directory in it.

Upgrade over 0.2.0; the Ubuntu installation is kept. On beta 2, Escape from Duckov, Townscaper and Counter-Strike 1.6 start from Steam with DroidDeck-Proton and Steam's default prefixes. Escape from Duckov starts from Steam with Steam's own Proton Experimental (ARM64) and reaches a level, five of five starts on beta 4, when the Steam client runs on Turnip. Beta 5 fixes a receive that beta 4 broke. With beta 7, Escape from Duckov reaches its title screen on Qualcomm's driver with Steam's own Proton and no launch options or profile; a level was not entered in that test.

## 修复

- Proton 下的 64 位 Windows 游戏可能在窗口出现几秒后退出（见于《逃离鸭科夫》）。Burrow 模拟系统调用期间到达的信号，交给程序时带的是 Burrow 自己的位置，ARM64 上的 Wine 无法从这里恢复。现在这类信号会在程序发起调用的位置送达。32 位游戏不受影响。
- Ubuntu 主目录里的绝对路径符号链接无法解析。通往共享文件的 `~/xdesx` 快捷方式因此失效，Proton 也无法在 Steam 默认库里新建 Wine 前缀，所以每个游戏都得配专用启动器。
- Steam 自带的 Proton（ARM64）无法启动。Wine 载入不了自己的 DLL（“failed to set protection … noexec filesystem?”），因为 Android 不允许应用执行写入过的文件映射；而每个 Proton 游戏所在的 Steam Linux Runtime 报“bwrap: Creating new namespace failed”。Burrow 现在两处都能处理。
- `ls /bin` 以及把指向目录的符号链接当目录打开，会报“Not a directory”。
- 高通原厂 Vulkan 驱动在自建根目录的沙盒里（每个 Proton 游戏所在的 Steam 运行时、Flatpak）也可用：驱动包和它依赖的 Android 目录在其中保持可见。
- 使用高通原厂 Vulkan 驱动时游戏可能黑屏（见于 Proton 下的《逃离鸭科夫》）。驱动无法编译“向常量插入位域”的着色器；这类着色器现在会先改写成等价形式再交给驱动。
- Ubuntu 26.04 的 `tar` 按带目录的路径打包文件时报“Cannot stat: Function not implemented”。

从 0.2.0 覆盖升级即可，Ubuntu 安装会保留。beta 2 上《逃离鸭科夫》、Townscaper 和 CS 1.6 已能用 DroidDeck-Proton 和 Steam 默认前缀从 Steam 启动。Steam 客户端用 Turnip 运行时，《逃离鸭科夫》可以用 Steam 自带的 Proton Experimental (ARM64) 从 Steam 启动并进入关卡，beta 4 上 5 次启动均成功。beta 5 修复 beta 4 引入的一处接收错误。beta 7 的修复装上后，《逃离鸭科夫》用 Steam 自带 Proton、不加启动选项和配置文件，即可在高通原厂驱动下到达标题画面；这次测试没有进关卡。
