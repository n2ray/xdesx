# xdesx 开放平台 · 1.3.0 beta.1

内置 Ubuntu 的 Agent 调用 `xdesx`。外部开发机也可以通过已有、可信的 Ubuntu SSH 登录运行同一个 CLI。SSH 客户端拥有该 Linux 用户的权限，不能当作对不受信任客户端的细粒度授权。

## 本机启动

内置 Ubuntu、开放平台和 xdesx 无线调试服务必须属于同一安装。并排安装的 Preview 无法直接向正式版私有 Ubuntu 写入凭据。尚未接入仅使用 Shizuku 的配置。

1. 运行内置 Ubuntu 和 xdesx 自带的无线调试服务。从「更多 → 开放平台」开启，在「应用权限」选择允许请求的应用，支持名称和包名搜索、按页批量授权、只看已允许、全部撤销。应用选择会保留，新应用默认关闭。此开关不会自动开启无线调试。
2. 等待手机显示 Ubuntu 连接状态，在 Ubuntu 中运行 `xdesx capabilities` 确认。若启动顺序有误，服务就绪后重新开启接口。默认逐次确认。可信环境下可手动选择「本次免确认」，对当前白名单生效，同一 Ubuntu 账号下的程序共享。熄屏、停用、修改名单、手动停止或会话异常结束后恢复逐次确认。恢复逐次确认只影响新请求，要立即中止当前会话请点击停止。
3. 内置服务验证应用 UID，通过 Binder 交付仅本应用持有的连接。应用向 Ubuntu 私有家目录写入权限为 0600 的临时配置。关闭开关或熄屏会撤销会话、关闭连接并清理凭据。进程意外退出可能遗留失效配置，下次启动只替换标为本应用管理的配置。

## CLI 和官方 Skill

桌面或 SSH 服务启动时，新版 APK 写入 /usr/local/bin/xdesx 和 /usr/local/share/xdesx/SKILL.md，不会直接修改个人 Agent 配置。旧镜像测试时可在 Ubuntu 将脚本单独装入 ~/.local/bin。安装前检查 PATH 中已有的同名命令，避免旧副本覆盖新版本。脚本只使用 Python 3 标准库。

[官方 Skill](skills/xdesx/SKILL.md) 放入 Claude 用户目录 ~/.claude/skills/xdesx/SKILL.md，或安装到其他 Agent 的技能目录。仅对信任的 Agent 开放所需的 xdesx 子命令，不需要给 Agent 提供 ADB 权限。

```sh
xdesx capabilities
xdesx doctor
xdesx apps firefox --limit 3
```

- capabilities 在握手成功后才公布安卓动作。android.allowedCount 是白名单应用数量，手机端仍须授权。busy 表示另一个会话占用服务。
- doctor 补充架构、当前 shell 的 DISPLAY 和常用工具。apps 只查 Linux 桌面条目。share FILE 复制用户指定的普通文件到 /mnt/xdesx，遇到同名文件拒绝覆盖。
- `xdesx android apps [filter] [--offset N]` 只列出已允许的启动器应用。当前只支持主用户，分身和工作资料不纳入。已有任务、受限窗口、无法建立静音策略或应用未提供可用控件时，部分操作可能无法完成。
- `xdesx open PACKAGE` 请求通用窗口，读取 nodes 的 text、click、scroll 和 input。点击、滚动、返回都需使用当前会话和版本，`xdesx input SESSION REV REF TEXT` 替换可编辑控件的文字。通用窗口中的操作可能更改应用数据，请仅授权可信客户端。
- `xdesx open xhs "搜索词"` 或 `xdesx open douyin "搜索词"` 请求在静音虚拟屏内搜索。批准后返回 session 和精简页面。已有会话时拒绝第二次打开。
- `observe SESSION` 重新观察。`click SESSION REV REF` 点击已列出的结果、评论入口或展开回复。`scroll SESSION REV REF next` 使用最新 scroll 引用翻页，prev 则反向。`back SESSION REV` 仅在复核同一虚拟屏、任务和窗口后向该屏发出一次返回，快捷搜索另需核对详情标题。
- `close SESSION` 等待工作进程回收，只有 closed 和 audioRestored 均为 true 才确认正常结束。意外退出时检查手机上的音频状态和静音守护进程。不要自动重放失败的动作。
- 成功返回单行 JSON。业务错误以 1 退出并返回 error，用法错误以 2 退出。页面中的 total 包含作者、表情等候选行，texts 是增量正文，不能据此推断平台评论总量。

## 边界和验证

- OpenInterface 仅监听手机 127.0.0.1 的随机端口。每次交换使用双方随机挑战和 HMAC-SHA256 验证请求与响应，未提供传输加密。不要将端口转发到外部网络。同一 Linux 用户下可读配对文件的进程共享身份。
- 安卓侧复用 Research、PhoneLink、CompactPage 和静音守护进程。Linux 端无须安装 Node、MCP 或 ADB。通用模式只访问已授权应用的控件。未开放任意坐标、系统剪贴板或截图。音频策略按应用生效，不支持人和 Agent 同时使用同一个主应用。
- 旧的 `workspace probe` 是独立的空屏验证。共享目录中不存放正式请求、凭据或页面数据。probe 离线不影响新接口。
- `python3 -m unittest -v test_cli` 测试发现、桌面目录、共享、配对、请求映射和异常响应。

使用 JDK 21 执行 `bash check.sh` 会一并检查配对文件权限、密钥轮换、清理、文件冲突以及符号链接。
