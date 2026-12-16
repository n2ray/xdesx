## xdesx 1.0.3

这次更新改进了内置 Ubuntu 的应用启动、软件包兼容性和冷启动音频。

- **从面板打开应用**　面板直接把启动请求交给正在运行的 Ubuntu 会话，省去一次额外的进程启动。首次打开时会等待会话就绪，收不到回复时也不会重复打开应用。
- **Ubuntu 26.04 软件包**　修复原版 uutils 命令有时认不出自己名称的问题，以及更新软件包时硬链接计数不一致的问题。保留现有系统的 coreutils 选择。
- **文件操作**　Burrow 复用打开文件时已读取的信息，减少首次查询文件属性时的额外查找，尤其适合一次处理大量文件的程序。
- **桌面声音**　修复冷启动后偶尔没有声音的问题。桌面会先准备好音频服务目录，确认服务能连接。如果服务在启动时提前退出，会自动重试一次。

**升级前请先保存工作，安装会重启桌面。** 在手机上覆盖安装 `xdesx.apk`，已有的 Ubuntu 环境会保留。使用无线投屏时，在接收设备上安装 `xdesx-receiver.apk`。本次接收协议未变，有线外屏无需安装接收端。

[使用手册](https://github.com/n2ray/xdesx/blob/v1.0.3/MANUAL.zh-CN.md) · [完整改动](https://github.com/n2ray/xdesx/compare/v1.0.2...v1.0.3)

## English

- **Launching apps from the panel** now sends requests directly to the running Ubuntu session, saving a process launch. The panel waits for the session to be ready on first use and avoids launching an app twice if a reply is lost.
- **Ubuntu 26.04 packages** now report consistent hard-link counts during package updates. Stock uutils commands correctly recognize the names used to invoke them. Existing installations keep their current coreutils selection.
- **File operations** reuse information Burrow collects when opening a file. This reduces the work needed for the first metadata query, especially for programs that handle many files at once.
- **Desktop audio** fixes an intermittent loss of sound after a cold start. The desktop prepares the audio service directory, checks that the service accepts connections and retries once if it exits early.

**Save your work before updating. The desktop will restart.** Install `xdesx.apk` over the existing phone app to keep your Ubuntu environment. For wireless casting, install `xdesx-receiver.apk` on the receiving device. The receiver protocol is unchanged. Wired displays need no receiver app.

[User manual](https://github.com/n2ray/xdesx/blob/v1.0.3/MANUAL.md) · [Full changelog](https://github.com/n2ray/xdesx/compare/v1.0.2...v1.0.3)
