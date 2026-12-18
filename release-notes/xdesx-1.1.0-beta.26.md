# xdesx 1.1.0-beta.26

## 简体中文

- 桌面开着时覆盖安装新版，首次启动也会接管外接键盘，不需要先退出再重开桌面。
- 共享 Mac 连接很快失败时，“连接”按钮会恢复，可以直接重试，不再停在“正在连接”。
- Mac 没有接受账户或密码时给出明确提示。之前保存的密码若被拒绝，下次连接会直接要求重新输入，不再反复使用同一个密码。
- 显示服务重启期间打开的 Android 窗口会等待新的服务，不再绑定到已经失效的服务。
- 新增自动检查：窗口管理器崩溃后由 xfwm4 接管，程序和最小化的窗口都会保留。

以上修改还需要实机确认。默认仍为兼容桌面。

## English

- After an update installed over an open desktop, the first start takes the external keyboard as well. The desktop no longer has to be ended and opened again.
- When the connection to a shared Mac fails quickly, the Connect button comes back for another try instead of staying at "Connecting".
- A Mac that does not accept the account or password now says so clearly. If a kept password was refused, the next connection asks for it again instead of trying the same one.
- Windows of Android apps opened while the display server restarts wait for the new server instead of being tied to the one that is gone.
- New automatic check: after a crash of the window manager xfwm4 takes over, and programs and minimised windows are kept.

These changes still need to be confirmed on a device. The compatible desktop remains the default.
