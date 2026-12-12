# Writing an xdesx profile · 编写应用配置

A profile is a small UTF-8 TOML file that names one application and carries no code: it picks that application's Vulkan
driver and may add one line of setup notes. xdesx ships no profiles and keeps no catalog of them, so this page plus
`xdesx-run profile export` is the whole format.

应用配置是一份很小的 UTF-8 TOML 文件，只包含数据：指定某个应用使用的 Vulkan 驱动，可选一行备注。xdesx 不自带配置，
也没有集中维护的目录，格式就是本页加 `xdesx-run profile export`。

```toml
schema = 2
app = "desktop:example.desktop"
notes = "Optional: one line of setup instructions"

[run]
gpu = "auto"
```

| Field · 字段 | Meaning · 写法 |
| --- | --- |
| `schema` | Required integer `2`, or `3` with dependencies. 必填整数，不加引号；声明依赖时写 `3`。 |
| `app` | Required. Copy `desktop:<desktop-file ID>` or `steam:<numeric AppID>` from the editor. 从配置面板复制准确 ID；Steam 商店链接中 `/app/` 后面的数字也可核对。 |
| `notes` | Optional top-level string, one printable line, up to 1024 characters. 顶层备注，例如游戏里需要手动设置的选项，只作展示。 |
| `[run].gpu` | `"auto"` (default), `"qualcomm"` or `"turnip"`。自动沿用桌面选择；原厂方案需要已启用原厂驱动的 Ubuntu 会话。 |

Put top-level fields first. Save a UTF-8 TOML under 16 KiB. Import it from Download, confirm the resolved profile, restart
the app and test it. Export and reimport to check that the settings survive. The exporter preserves settings and the
`notes` field; comments belong to the source file. 顶层字段写在所有表之前，文件小于 16 KiB。导入后重启应用测试；
导出再导入可以确认设置仍在。注释只属于源文件，导出时会丢失。

## 可复制的 AI 提示词

```text
请按 xdesx 的 profiles/AUTHORING.md 帮我写一份应用配置（TOML）。
应用名和精确的 desktop ID 或 Steam AppID：
我的机型、GPU、驱动及运行时版本：
我实际测试了什么，结果如何：
需要用户在应用里手动设置什么：

先检查资料。缺少准确 ID 或实测依据时先向我提问；不要猜测或声称已经验证。
只使用官方支持的字段。手动操作写在顶层 notes，不添加可执行命令或本机路径。
```

## Copyable AI prompt

```text
Use xdesx's profiles/AUTHORING.md to draft one application profile (TOML).
My app name and exact desktop ID or Steam AppID:
Device, GPU, driver and runtime versions:
What I actually tested and observed:
Manual settings a user needs:

Ask me for missing IDs or evidence. Use only supported fields. Put manual settings in notes.
Never invent hashes or test results.
```

## Dependency checks · 声明运行依赖

Schema 3 adds a `[dependencies]` table: `ubuntu` maps native Ubuntu package names to `"*"` or a minimum Debian version,
`steam_apps` lists Steam tool AppIDs, `steam_tools` lists custom compatibility tool directory names, and `manual` lists
setup steps a person has to do. Only declare what you have verified.

```toml
schema = 3
app = "steam:70"
notes = "Half-Life on the vendor driver"

[run]
gpu = "qualcomm"

[dependencies]
steam_tools = ["my-proton-build"]
manual = ["Set the game's audio device to the desktop's"]

[dependencies.ubuntu]
libvulkan1 = "*"
```

The importer checks the local installation and previews the Ubuntu package transaction. Users can approve it, skip
installation or cancel. Steam manages its own downloads and compatibility selections. Importing a profile preserves
saves and prefixes. 导入时会预览 APT 将安装或更新的包和大小，确认后才安装；游戏本体、Steam 组件和存档仍由用户管理。
