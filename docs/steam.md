# Steam on xdesx · Steam 实测记录

## 中文

本次在小米手机上使用 Ubuntu core r2、Adreno 830、有线外屏和实体键鼠，实测了 Townscaper 和 Counter-Strike 1.6。以下记录区分 APK 自带的能力和需要用户准备的运行环境。

### xdesx 提供什么

| 能力 | 所在版本 |
| --- | --- |
| Burrow 跟踪 guest 共享映射，在线程退出或持锁进程被杀时恢复可验证的 robust futex，并支持核验本机会话的回环连接归属 | 实验分支，已打入 beta.6 |
| 从顶部 panel 的应用块右键移动窗口，为 Linux 应用启用系统标题栏并记住选择 | 实验分支，已打入 beta.6 |
| HDMI 下为 Linux 游戏捕获实体鼠标相对位移，并保持实体按键的按下和释放状态 | 实验分支，已打入 beta.6 |

这些改动可供其他 Linux 应用使用。0.1.3 正式包早于这批改动。可以从这里查阅[实验分支](https://github.com/n2ray/xdesx/tree/experiment/burrow-managed-maps)。

### Ubuntu 和 Steam 的准备

1. 在 xdesx 安装 Ubuntu 核心，使用 Ubuntu 桌面终端启动 ARM64 Steam 客户端。这样 Steam 会连接当前的 X 桌面。ARM64 客户端的获取流程可参考 [Armbian 的 Steam 文档](https://docs.armbian.com/software/steam/)。
2. 为需要 x86 库的组件准备 FEX 和含 32 位库的 x86-64 RootFS。测试机将这份用户安装的 RootFS 提供在 `/usr/share/guestos/fex-mesa`，Steam 启动器同时向 FEX 提供其中的 x86-64 和 i386 库路径。它与 xdesx 的 Ubuntu core r2 分开维护。[FEX 项目](https://github.com/FEX-Emu/FEX)
3. 游戏和 Wine 前缀放在 Ubuntu 的默认 Steam 库和 Linux 文件系统。这里支持前缀依赖的符号链接。在这台小米上，系统缺少嵌套用户命名空间支持，Steam Linux Runtime 的 pressure-vessel 在启动 bwrap 时失败。实测使用单独安装的 [DroidDeck-Proton](https://github.com/Droid-Deck/DroidDeck-Proton/releases) 11-14.2。
4. 测试机为每个游戏在 `~/.local/share/Steam/compatibilitytools.d/` 注册了独立启动器。重启 Steam 后，在游戏的「属性 → 兼容性」选对应工具，再从默认库点「开始」。这些启动器、游戏和前缀均由用户安装配置，干净安装的 APK 里没有预置这些选项。

### 两款游戏的配置

| 游戏 | 实测配置和结果 |
| --- | --- |
| Townscaper（AppID 1291340） | 32 位 Windows 版，通过 DroidDeck-Proton 从默认库启动，D3D11 使用 Adreno GPU。重复启动沿用同一个前缀，测试机路径为 `~/.local/share/townscaper-test/compat-dd/pfx`。保留这个前缀即可沿用里面的存档。 |
| Counter-Strike 1.6（AppID 10） | Linux 版是 i386，在这台设备上未能进地图。实测跑通的是 Windows 客户端和本机 HLDS，使用单独前缀 `~/.local/share/xdesx-cs-test/compat/pfx`。已进 de_dust2 选队和移动，覆盖本地对局。 |

**CS 的两项兼容设置只用于这个游戏。** 在 CS 启动器中设 `LIBGL_KOPPER_DISABLE=true`，避开测试机 Zink/Kopper 的崩溃点，保留 GPU 加速。客户端和本机 HLDS 的 Wine 环境另设 `WINEDLLOVERRIDES=nsiproxy.sys=d`。排查时已看到本机 UDP 请求和回包，卡住的是 Wine 查询本地适配器的步骤。其他游戏继续使用各自的环境。

**游戏键鼠。** 在 HDMI 上聚焦游戏，从手机工具栏开启游戏直通；如焦点仍在手机，点一下外屏游戏窗口。CS 控制台设 `m_rawinput 1`。实测长按 W 可连续行走，实体鼠标左右移动可平滑转动视角。联机服务器、反作弊和其他 GPU 尚待验证。

## English

On a Xiaomi phone with Ubuntu core r2, an Adreno 830, HDMI and physical input devices, we tested two games from the default Steam library.

- **APK support.** The beta.6 experimental build includes Burrow shared-mapping tracking, robust-lock recovery and loopback connection ownership checks. The panel supports moving Linux windows and remembering a system title bar preference. Linux game input captures relative mouse motion and preserves physical key-down and key-up events. These changes postdate the 0.1.3 stable release.
- **User setup.** Launch native ARM64 Steam from a terminal on the Ubuntu desktop. Install FEX with an x86-64 RootFS containing 32-bit libraries and keep the library and Wine prefixes on the Linux filesystem. On the test phone, stock pressure-vessel could not start bwrap because nested user namespaces were unavailable. We installed DroidDeck-Proton 11-14.2 and registered a separate launcher per game under `~/.local/share/Steam/compatibilitytools.d/`. Restart Steam, then select the launcher in the game's **Properties → Compatibility**. These launchers are local to the test installation.
- **Townscaper (1291340).** The 32-bit Windows build launched from Steam with GPU-accelerated D3D11. Reuse its existing Wine prefix to retain saves.
- **Counter-Strike 1.6 (10).** The working setup used the Windows client and a local HLDS server in a dedicated prefix. We set `LIBGL_KOPPER_DISABLE=true` for CS and `WINEDLLOVERRIDES=nsiproxy.sys=d` for its client and server. With `m_rawinput 1` and xdesx game input enabled, the player could turn smoothly and hold movement keys on de_dust2. This test covered local play.
