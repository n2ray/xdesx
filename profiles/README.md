# xdesx application profiles

A profile is one TOML file for one app: which Vulkan driver it runs on, and one line of setup notes. xdesx ships no
profiles — every profile in a guest is one its user wrote or imported from a file. A fresh installation uses the
Ubuntu GPU setting until you create one.

| Field | Meaning |
| --- | --- |
| `schema` | `2`, or `3` when the profile declares dependencies. |
| `app` | `desktop:<desktop-file ID>` or `steam:<numeric AppID>`. |
| `notes` | Optional, one printable line of up to 1024 characters, shown as text. |
| `[run].gpu` | `"auto"` (default: the desktop's setting), `"qualcomm"` (the vendor driver) or `"turnip"`. |
| `[dependencies]` | Schema 3 only: `ubuntu`, `manual`, `steam_apps`, `steam_tools`. |

## Create, import, share

1. Write the file, or take one from somebody who tested the app. Save it as UTF-8 under 16 KiB.
2. Put it in the phone's Download folder (enable phone storage in xdesx Linux settings) and open
   **Compatibility Profiles → Import**, or write it into `~/.config/xdesx/profiles/` by hand.
3. Its `app` decides which application the profile applies to. Relaunch the app. Steam Launch Options can use
   `xdesx-run -- %command%`; a custom compatibility tool may already call the wrapper.
4. **Export** writes a portable file to Download, so a profile can be shared as it is. **Reset** removes that
   application's override. Games, prefixes and drivers are installed separately and are not part of a profile.

## 应用配置

一个应用一份 TOML：用哪个 Vulkan 驱动，加一行备注。xdesx 不自带任何配置，guest 里的每份配置都由用户编写或导入。
新装默认沿用 Ubuntu 的驱动设置。

1. 自己写，或使用别人实测过的文件；UTF-8，小于 16 KiB。
2. 放到手机 Download（先在 xdesx Linux 设置里启用手机存储），打开「应用兼容性配置 → 导入」；也可直接写入
   `~/.config/xdesx/profiles/`。
3. 文件里的 `app` 决定配置对应哪个应用，重启应用生效。Steam 的启动选项可以写 `xdesx-run -- %command%`。
4. **导出**把配置写成可分享的文件放到 Download；**恢复默认**只移除该应用的用户配置。游戏、前缀和驱动另行安装。

[Writing guide and AI prompts · 字段说明与 AI 提示词](AUTHORING.md)
