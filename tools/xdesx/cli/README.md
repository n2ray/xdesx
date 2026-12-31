# xdesx 开放平台

内置 Ubuntu 里的程序用 `xdesx` 命令操作白名单内的安卓应用。应用在独立、静音、不抢焦点的虚拟屏上运行，用户照常使用手机或桌面，完成后可以把应用原样接到 xdesx 桌面上。用法见 [官方 Skill](../../../skills/xdesx/SKILL.md) 和 `xdesx --help`。

## 使用条件

- Android 14 及以上，内置 Ubuntu 已安装，xdesx 无线调试服务正在运行。仅使用 Shizuku 的配置尚未接入。
- 手机「更多 → 开放平台」已启用。默认关闭，打开后一直有效，关闭时保留白名单，命令返回 `PLATFORM_OFF`。
- 要操作的安卓应用在「应用白名单」里。白名单只管安卓应用，空着时仍能用 `status`，也能用 `show 文件` 在桌面上打开 Linux 文件。只支持手机主用户的应用。
- 用内置 Ubuntu 桌面用户 `xdesk` 运行 `xdesx status`。通过 SSH 登录后先用 `id -un` 确认身份。连接配置按用户主目录查找，`root` 下的 `ANDROID_OFFLINE` 可能是用户不对。此时用 `su - xdesk -c 'xdesx status'` 复查，后续命令也要以 `xdesk` 运行。

新版 APK 会写入 /usr/local/bin/xdesx 和 /usr/local/share/xdesx/SKILL.md，不改动个人 Agent 配置。脚本只用 Python 3 标准库。

## 组成

| 部分 | 位置 | 作用 |
| --- | --- | --- |
| `xdesx` 命令 | Ubuntu | 把一条命令签名后发到手机回环地址 |
| `OpenPlatform` | 应用进程 | 总开关、白名单、通知和停止按钮、把应用交给桌面窗口 |
| `OpenInterface` | shell 服务 | 核对签名和白名单，管理唯一的会话 |
| `OpenWorker` | shell 子进程 | 虚拟屏、读页面、点击和输入。它一结束，虚拟屏随之消失 |
| `assets/ai/session.sh` | shell 子进程 | 会话期间按应用静音，任何方式结束后恢复 |

## 边界

- 服务只监听 127.0.0.1 的随机端口，每次请求和应答都用 HMAC-SHA256 核对，内容不加密。不要转发这个端口。
- 白名单在安卓一侧检查，用来防止误操作。同一 Ubuntu 账号下的程序和 SSH 登录者共用一个身份，拥有 ADB 权限的程序不受白名单约束。
- `open --file` 只把 /mnt/xdesx 里的这一个文件以只读方式授权给目标应用，会话结束后不收回，手机重启后失效。
- 隐藏屏有独立焦点，不影响用户。这项系统能力从 Android 14 起才有，更早的系统上开放平台不可用，xdesx 的其他功能不受影响。
- 静音按应用生效，不改系统音量。用户正在前台使用或正在播放的应用不会被接管。

## 检查

用 JDK 21 执行 `bash check.sh`。
