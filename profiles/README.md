# xdesx application profiles

Requires xdesx 0.1.3-beta.23 or later and its Ubuntu environment. Each optional TOML applies to one desktop ID or Steam AppID. A fresh installation uses the Ubuntu GPU setting until you import or create a profile.

| Application | Tested setup | Notes |
| --- | --- | --- |
| [Townscaper](steam.1291340.toml) | Xiaomi 15 Ultra, Adreno 830, Qualcomm Vulkan, DroidDeck-Proton 11-14.2, x32 DXVK 2.6.2 | Verifies the two game-local DLLs before enabling the Wine 32-bit mapping layer. Keep the existing prefix. |
| [Counter-Strike 1.6](steam.10.toml) | Same phone, Turnip, Steam AppID 10 | Set `m_rawinput 1` in the game console for an external mouse. |
| [Google Chrome for Ubuntu](desktop.google-chrome.desktop.toml) | Same phone, Qualcomm Vulkan, VA-API H.264 playback | Close all Chrome instances before changing drivers. |

## Import and share

1. Download the **raw TOML** into the phone's Download folder. Enable phone storage in xdesx Linux settings.
2. Open **Compatibility Profiles → Import** and select the file. The file's ID determines which app receives it. Confirm replacement only if you intend to change its saved settings.
3. Relaunch the app. Steam Launch Options can use `xdesx-run -- %command%`; a custom compatibility tool may already call the wrapper.
4. **Export** writes a portable file to Download. **Reset** removes that application's override. To edit by hand, open the file in `~/.config/xdesx/profiles/`. Prefixes, DLLs and games are installed separately.

## Contribute

Open a PR with one schema-2 TOML per app and a table entry above. Give the app ID, device/GPU, driver, runtime versions and what you actually tested. Use optional top-level `notes` for one line of user instructions (up to 1024 printable characters). Notes are displayed as text. For an existing app with a different tested combination, propose a separately named variant; importing it replaces the profile for that ID. Exclude credentials, device paths, commands to execute and game files.

## 导入和贡献

下载表格中应用的原始 TOML 到手机的 Download。启用手机存储后，打开「应用兼容性配置 → 导入」，确认应用 ID，重新启动应用即可。导出文件可直接分享；恢复默认只移除该应用的用户配置。新装默认没有应用配置。

欢迎通过 PR 提交一份 TOML 并更新表格。请注明机型、GPU、驱动、运行时版本和实测结果。`notes` 用来写额外操作，例如在 CS 控制台设置 `m_rawinput 1`；由用户在游戏中设置，xdesx 不会执行备注里的文字。

## GitHub catalog · 在线配置库

Starting with beta.24, open **Compatibility Profiles → Import from GitHub**, select an installed app or Steam game, review its tested environment, GPU and notes, then confirm. Replacing a personal profile requires a separate confirmation. The catalog matches apps locally.

从 beta.24 起，可在「应用兼容性配置」中选择「从 GitHub 导入」。列表仅显示匹配本机已安装应用的条目。点开查看实测机型、驱动和备注，确认后导入；如有个人配置，会另行询问是否覆盖。

[Writing guide and AI prompts · 字段说明与 AI 提示词](AUTHORING.md) · [Complete annotated TOML · 可导入的完整示例](steam.1291340.toml)
