
# Security and privacy

<p align="center"><b>Android holds the phone. Inside the Linux desktop there is one user, and the programs in it trust each other.</b></p>

xdesx's container runtime is not a security boundary — no more than proot, which it replaces. What
holds is Android: the app runs as its own uid under `untrusted_app`, so a Linux program cannot reach
the app's data, other apps, or the rest of the phone. The one door you can open is the
[open platform](#the-open-platform). Inside that border there is one uid, one X
display and one clipboard for every program you install. Treat the desktop like a laptop where every
program runs as the same account with everything mounted: install what you would run there.

## What the border is

| | |
|---|---|
| Held by Android | The app's data, other apps, `/data`, the system. A guest program that reads the app's memory gets `EPERM`; `/proc` shows it only its own processes. |
| Not held | Isolation between the programs in the desktop. `process_vm_readv` between two of them is not refused: a browser's cookies, a password manager's vault and a Steam login are readable by any other program in the same desktop. |
| Not held | A permission model in the guest. Every file in the Linux system is owned by the app's uid, so the kernel's owner check passes whatever the mode bits say: the guest's "root" is emulated, and any program can read or rewrite `/etc/shadow`, the SSH host keys and `authorized_keys`. |
| Not held | Browser sandboxes. Chromium runs with `--no-sandbox`, Electron with `ELECTRON_DISABLE_SANDBOX=1`, and Firefox's content, GMP, RDD and socket-process sandboxes are off: a renderer bug is a program in your desktop, not a sandbox escape. |

## What a user has to know before installing something

- **Your phone's storage.** When storage access is granted, the phone's own files are mounted for the
  whole session (`/mnt/phone`): every program in the desktop can read, change, encrypt or upload your
  pictures and documents. Other apps' `Android/data` is refused; that is the only scoping there is.
- **Microphone and camera.** A program starts the microphone by creating a file in the guest
  (`/tmp/xdesk-mic-on`), and the cameras by opening `/dev/video0` and up, which are V4L2 devices
  Burrow presents — there is no per-program question, only the app's one Android permission.
- **SSH.** The desktop's SSH accepts keys only, never passwords, and the keys it accepts are written by
  the app, not kept in the guest. But any program in the guest can add a key to the guest's
  `authorized_keys` or replace the host keys, and `sudo` does not ask for a password: guest code
  execution is root over SSH, and with "LAN access" on, root on your network.
- **The browser display has no pairing code and no encryption you can rely on.** While its switch is on,
  anyone who can reach the phone's address sees the desktop and hears its sound, and someone on the same
  network can read the connection. A browser works the desktop only after you allow it on the phone; the
  phone then knows it by an identifier that also crosses the network in the clear. The switch is off until
  you turn it on and goes off when xdesx ends. The wireless receiver asks for a pairing code, but its stream
  is not encrypted either.
- **A post-install script is root.** `apt install` runs maintainer scripts inside the guest: a package
  you did not mean to install is as dangerous as on a laptop, more so because the desktop has your
  phone's storage mounted.
- **Untrusted pages belong in Android Chrome.** A drive-by in a Linux browser escapes only to the
  guest — from where it reads your session, your files and your logins.

### The open platform

The open platform (Android 14 and later) lets programs in the desktop work Android apps through xdesx's shell
service. It is off until you turn it on under **More → Open platform**.

- **What it opens.** Any program in the desktop, and anyone logged in to it over SSH, can read the pages of an
  allowed app, take pictures of its screen, tap and type in it, with the accounts you are signed in to there. xdesx
  does not ask again for each step. Leave out apps whose misuse would hurt, such as banking and payment.
- **What the list is.** It prevents mistakes, it is not a wall against a malicious program. Android's side checks
  it for every session, but all programs in the desktop share one identity, and a program that has got hold of
  ADB on this phone does not need xdesx at all.
- **Where the content goes.** xdesx sends nothing anywhere. The agent gets the text and pictures of the page and
  may pass them on to the model service it uses. Text on a page can also try to give the agent orders.
- **How it is guarded.** The service listens on `127.0.0.1` on a random port. Requests and answers are signed with
  HMAC-SHA256, not encrypted. The key is new for each connection and sits in `~/.config/xdesx/open-v1.json`, which every
  program in the desktop can read. Do not forward the port.
- **What stays behind.** The last picture of each session stays in `~/.cache/xdesx` until you delete it. A file given to
  an app with `open --file` stays in `/mnt/xdesx`, and the app may read that one file until the phone restarts.
- **Stopping it.** **Stop working** in the notification ends the session. Taking an app off the list ends work
  in it. The switch ends everything.

### Android widgets on shared screens

Android may ask you to authorize or configure a provider on your phone. A widget becomes part of the visible desktop. Anyone viewing that display or a wireless stream can see the contents it renders, including messages and appointments. Check the layout on the screen you intend to share. Switch back to that screen to remove a sensitive widget.

## What to do

1. Install only software you would run as yourself, and prefer the distribution's packages to scripts
   piped from the internet.
2. Keep SSH's "LAN access" off unless you use it, and keep its key list to keys you know.
3. Open untrusted links in Android Chrome, not in the Linux browser.
4. Use the browser display on your own network or Tailscale, not on a public Wi-Fi, and turn it off when
   you are done. Allow only your own browsers to work the desktop.
5. Grant storage when you need it; a session without it has no access to the phone's files.
6. Allow only the apps an agent needs, run only agents you trust, and turn the open platform off when you do not use it.
7. Watch what a program does: the app's log, and `/tmp` in the guest, are where its output and its
   errors land.

## What is not there yet

Per-program storage and microphone/camera consent with an audit line; `process_vm_readv` refused
between guest programs; secrets kept in the Android keystore instead of the guest; and a locked-phone
policy that stops the X server accepting new programs while the screen is locked. Each one is a
change to the app and to the runtime, not a setting: until they exist, the paragraph at the top of
this page is the whole guarantee.

## Reporting a vulnerability

See the [xdesx reporting instructions](../SECURITY.md). Public reports must omit credentials, key material and private files.

---

# 安全与隐私

<p align="center"><b>Android 守着这台手机。Linux 桌面里只有一个用户，桌面里的程序彼此信任。</b></p>

xdesx 的容器运行时不是安全边界——它取代的 proot 也不是。真正起作用的是 Android：应用以自己的
uid 跑在 `untrusted_app` 下，Linux 程序够不到应用的数据、其他应用和手机的其他部分。唯一可以由你打开的口子是
[开放平台](#开放平台)。在这个边界里面，你装的每个程序共用一个 uid、一个 X 显示、一个剪贴板。把它当成一台"每个程序都以同一个账号
运行、什么盘都挂着"的笔记本：只装你在那种机器上愿意跑的东西。

## 边界在哪里

| | |
|---|---|
| Android 守住的 | 应用自己的数据、其他应用、`/data`、系统。客人程序读应用的内存会被 `EPERM` 拒绝；`/proc` 只给它看自己的进程。 |
| 没有守住的 | 桌面里程序之间的隔离。程序之间的 `process_vm_readv` 不被拒绝：浏览器的 cookie、密码管理器的库、Steam 登录，桌面里任何别的程序都能读。 |
| 没有守住的 | 客人里的权限模型。Linux 系统里每个文件都属于应用的 uid，所以不管权限位怎么写，内核的属主检查都能过：客人的 root 是模拟的，任何程序都能读或改 `/etc/shadow`、SSH 主机密钥和 `authorized_keys`。 |
| 没有守住的 | 浏览器沙箱。Chromium 用 `--no-sandbox`，Electron 用 `ELECTRON_DISABLE_SANDBOX=1`，Firefox 的内容、GMP、RDD 和 socket 进程沙箱都关着：渲染进程的一个漏洞就是你桌面里的一个程序。 |

## 装东西之前要知道的

- **手机上的存储。** 一旦授权存储，手机自己的文件就为整个会话挂着（`/mnt/phone`）：桌面里每个
  程序都能读、改、加密或上传你的照片和文档。其他应用的 `Android/data` 会被拒绝，这是唯一的
  范围限制。
- **麦克风和相机。** 程序在客人里创建一个文件（`/tmp/xdesk-mic-on`）就打开麦克风；打开
  `/dev/video0` 及之后的节点就打开相机——它们是 Burrow 呈现的 V4L2 设备，没有逐程序的询问，
  只有应用那一层 Android 权限。
- **SSH。** 桌面的 SSH 只认密钥、不认密码，密钥由应用保管而不是放在客人里。但客人里的任何程序
  都能往客人的 `authorized_keys` 里加一把钥匙或者换掉主机密钥，`sudo` 又不问密码：客人的代码执行
  就是 SSH 上的 root，开着"局域网访问"时就是你网络上的 root。
- **网页显示没有配对码，也没有可靠的加密。** 开关打开时，能访问手机地址的人都能看到桌面、听到声音，
  同一网络里的人也能读取这条连接。浏览器要在手机上允许后才能操作桌面；之后手机靠一个标识认出它，
  这个标识同样在网络上明文传输。开关默认关着，结束 xdesx 时也会关闭。无线接收器要配对码，但画面
  同样不加密。
- **安装脚本就是 root。** `apt install` 在客人里跑维护脚本：装错一个包，后果和笔记本上一样严重，
  而且桌面还挂着手机存储。
- **不可信的网页留给 Android 版 Chrome。** Linux 浏览器里的恶意页面最多逃到客人里——而客人里有你
  的会话、文件和登录。

### 开放平台

开放平台（Android 14 及以上）让桌面里的程序通过 xdesx 的 shell 服务操作 Android 应用。它默认关闭，由你在
「更多 → 开放平台」打开。

- **打开了什么。** 桌面里的任何程序，以及通过 SSH 登录的人，都能读取白名单内应用的页面、截取它的画面、点击和
  输入，用的是你在应用里登录的账号。xdesx 不会逐次询问。银行、支付这类误操作后果严重的应用不要加入。
- **白名单是什么。** 它防止误操作，不是挡住恶意程序的墙。Android 一侧每次会话都会检查白名单，但桌面里的程序
  共用一个身份，而已经拿到这台手机 ADB 权限的程序根本不需要经过 xdesx。
- **内容去了哪里。** xdesx 不会把内容发往任何地方。Agent 会拿到页面的文字和截图，并可能发给它使用的模型服务。
  页面上的文字也可能试图给 Agent 下指令。
- **怎么保护的。** 服务只监听 `127.0.0.1` 的随机端口。请求和应答用 HMAC-SHA256 签名，没有加密。密钥每次接通时
  重新生成，放在 `~/.config/xdesx/open-v1.json`，桌面里的程序都能读到。不要转发这个端口。
- **会留下什么。** 每个会话的最后一张截图留在 `~/.cache/xdesx`，需要自己删除。用 `open --file` 交给应用的文件
  会留在 `/mnt/xdesx`，在手机重启之前，应用可以读取这一个文件。
- **怎么停下。** 点通知里的「停止操作」会结束会话。把应用移出白名单会停止对它的操作。关闭开关会停止全部操作。

### 共享屏幕上的 Android 小组件

添加组件时，Android 可能要求在手机上授权或配置。小组件会随桌面显示，外屏旁观者和无线显示的观看者都可能看到组件中的邮件、日程等内容。共享前请检查目标屏幕的布局。移除敏感组件时需切回相应屏幕。

## 该怎么做

1. 只装你自己会以本机身份运行的东西，优先发行版的包，少用从网上直管道进来的脚本。
2. 不用 SSH 时把"局域网访问"关掉，密钥列表只留自己认识的。
3. 不可信的链接用 Android 版 Chrome 打开，别用 Linux 里的浏览器。
4. 网页显示只在自己的网络或 Tailscale 里用，别在公共 Wi-Fi 上开，用完关掉。只允许自己的浏览器操作桌面。
5. 需要时才授权存储；没有授权就没有对手机文件的访问。
6. 白名单只加 Agent 需要的应用，只运行信任的 Agent，不用时关闭开放平台。
7. 看程序在做什么：应用的日志和客人里的 `/tmp` 是它输出和报错落地的地方。

## 还没有的

逐程序的存储与麦克风/相机授权和审计记录；程序之间拒绝 `process_vm_readv`；把密钥放进 Android
keystore 而不是客人里；锁屏时让 X 服务器不再接受新程序的策略。每一条都要改应用和运行时，不是
一个开关：在它们存在之前，这一页最上面那段话就是全部保证。

## 报告漏洞

参阅 [xdesx 安全问题反馈说明](../SECURITY.md)。请勿在公开反馈中提交密码、密钥或私人文件。
