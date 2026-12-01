# Writing an xdesx profile · 编写应用配置

Use the [annotated Townscaper TOML](steam.1291340.toml) as the complete, importable example. It contains every supported schema-2 field. For an ordinary desktop app start with [Chrome](desktop.google-chrome.desktop.toml). Use the file’s **Raw** button to download it.

[Townscaper 完整示例](steam.1291340.toml)带有逐段注释，可以直接导入。一般应用只需两三个字段，参见 [Chrome 最小实测示例](desktop.google-chrome.desktop.toml)。要下载文件，在 GitHub 文件页点 **Raw**。

| Field · 字段 | Meaning · 写法 |
| --- | --- |
| `schema` | Required integer `2`。必填整数，不加引号。 |
| `app` | Required. Copy `desktop:<desktop-file ID>` or `steam:<numeric AppID>` from the editor. 从配置面板复制准确 ID；Steam 商店链接中 `/app/` 后面的数字也可核对。 |
| `notes` | Optional top-level string, one printable line, up to 1024 characters. 顶层备注，例如游戏里需要手动设置的选项，只作展示。 |
| `[run].gpu` | `"auto"` (default), `"qualcomm"` or `"turnip"`。自动沿用桌面选择；原厂方案需要已启用原厂驱动的 Ubuntu 会话。 |
| `[qualcomm.wine32_placed]` | Optional table for a verified Wine 32-bit mapping workaround. Use 1–8 game-local DLL basenames and their SHA-256 values (64 lowercase hexadecimal characters). 仅在确实验证过该兼容层时添加。键是加引号的 DLL 文件名，值从实际文件计算，例如 `sha256sum d3d11.dll dxgi.dll`。普通应用可省略整段。 |

Put top-level fields first. Save a UTF-8 TOML under 16 KiB. Import it from Download, confirm the resolved profile, restart the app and test it. Export and reimport to check that the settings survive. The exporter preserves settings and the `notes` field; comments belong to the source file.

提交 PR 时，一并更新 [index.toml](index.toml) 的 `[[profile]]` 条目：填入相同的 `app`、可读名称 `name`、实测机型与运行环境 `tested`、文件名 `file` 和 **最终 TOML 文件本身**的 `sha256`。可用 `sha256sum 文件名.toml` 计算；改注释也要重算。详情页用这些数据展示实测环境并校验下载。该摘要和 TOML 里游戏 DLL 的摘要分别对应不同文件。

For a PR, update the catalog table in README and the matching index entry. Report the device, GPU, runtime versions, what you tested and any limitations. Compute the index checksum from the final TOML bytes.

## 可复制的 AI 提示词

```text
请按 xdesx 官方 profiles/AUTHORING.md 和 Townscaper 完整示例，帮我写 schema 2 TOML。
应用名和精确的 desktop ID 或 Steam AppID：
我的机型、GPU、驱动及运行时版本：
我实际测试了什么，结果如何：
需要用户在应用里手动设置什么：
是否实测依赖 Wine 32 位映射兼容层，若是，提供实际 DLL 文件名与 sha256sum 输出：

先检查资料。缺少准确 ID 或实测依据时先向我提问；不要猜测或声称已经验证。
只使用官方支持的字段。手动操作写在顶层 notes，不添加可执行命令或本机路径。
普通应用省略 qualcomm.wine32_placed。请给出可导入的 TOML，再单独给 PR 的实测摘要。
索引校验值由我保存最终文件后计算，请给出对应命令，不要编造摘要。
```

## Copyable AI prompt

```text
Use the official xdesx profiles/AUTHORING.md and annotated Townscaper example to draft schema-2 TOML.
My app name and exact desktop ID or Steam AppID:
Device, GPU, driver and runtime versions:
What I actually tested and observed:
Manual settings a user needs:
Verified Wine 32-bit mapping requirement and actual DLL SHA-256 output, if applicable:

Ask me for missing IDs or evidence. Use only supported fields. Put manual settings in notes.
Omit the optional DLL table unless verified. Return importable TOML and a separate PR test summary.
Give me the command to hash the final TOML for the catalog. Never invent hashes or test results.
```


## Dependency checks · beta.25

See the [Townscaper example](examples/townscaper-dependencies.toml). Use schema 3 when declaring dependencies. Under `[dependencies.ubuntu]`, enter native Ubuntu package names with `"*"` or a minimum Debian package version. Under `[dependencies]`, optional `steam_apps` lists installed Steam tool AppIDs, `steam_tools` lists custom compatibility tool directory names and `manual` lists human-readable setup steps. Only declare requirements you have verified. Notes and manual steps are displayed as text.

The importer checks the local installation and previews the Ubuntu package transaction. Users can approve it, skip installation or cancel. Steam manages its own downloads and compatibility selections. Importing a profile preserves saves and prefixes.

### 声明运行依赖

从 beta.25 起，可参考[城镇叠叠乐示例](examples/townscaper-dependencies.toml)用 schema 3 描述实测依赖。`dependencies.ubuntu` 写 Ubuntu 本机架构的软件包及最低版本，任意版本写 `"*"`。Steam 官方工具用 `steam_apps` 写 AppID，自定义兼容工具用 `steam_tools` 写目录名。需要用户自己完成的步骤写进 `manual`。请 AI 辅助编写时，把本机实测过的包名、版本、工具和额外步骤提供给它，让它把无法确认的依赖留空。

导入时会预览 APT 将安装或更新的包和大小，确认后才安装。游戏本体、Steam 组件和存档仍由用户管理。已有 schema 1、2 的配置可继续导入。
