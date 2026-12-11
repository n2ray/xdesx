## 桌面与窗口

- **自己画边框的窗口全屏铺满**：Chrome、Electron 这类自己画标题栏的程序，用窗口管理器全屏（Alt+F11、顶栏的窗口菜单）时，画面不再被自己的边框挤掉一圈，四周不露出桌面；程序自己按 F11 的结果和以前一样。
- **窗口标题干净了**：Ubuntu 的窗口标题不再带“(on xdesk)”后缀。
- **Steam 的窗口怎么移动**：它自己画的标题栏在 X11 上拖不动（这是 Steam 自己的问题，换哪个窗口管理器都一样）。按住 Alt 拖动窗口，或者让窗口管理器按窗口类给它画标题栏，手册和 Steam 指南里都写了。

## 显示与外屏

- **外屏按自己的帧率走**：75、90、144 Hz 的显示器以前会被手机的 vsync 量化成 37.5、45、48 帧，现在桌面的节拍落在自己的栅格上，请求多少帧就多少帧。
- **屏幕的物理尺寸是真的**：显示器报告自己的毫米尺寸，`xdpyinfo` 和程序看到的 DPI 一致；这块唯一的输出也被标成主屏，GTK4 和 Qt6 程序认得出。
- **缩放只有一个主人**：这块屏幕的设置由顶栏持有并公布，GTK 程序不再各按 1 倍画；横屏时顶栏两端还会避开手机的圆角。

## 显卡驱动

- **一套 Mesa**：桌面的 GL、GLES、GBM、Turnip 和视频解码器现在是同一个构建、同一份补丁。以前两份 Mesa 的符号会互相顶掉，程序报“链接或二进制加载失败，没有日志”；现在只有一份，不会再对不上。
- **GPU 只列一次**：Turnip 用 Ubuntu 认得的名字注册 Vulkan 驱动，Vulkan 程序在设备列表里只看到一个设备。
- **高通原厂驱动能用了**：Chrome、Steam 的 webhelper 和 Electron 程序（VS Code、Discord）的 GPU 进程不再崩；原厂驱动的会话里窗口不再是黑的；Firefox 的视频不再是绿的。
- 在设置里换 Linux 显卡驱动，选项下面直接有「重启 Ubuntu」。

## 视频

- **每个程序都硬解**：Chrome、Chromium、Firefox、mpv、VLC、GStreamer，任何说 VA-API 的程序都用手机的硬件解码器，不要命令行参数、不要包装脚本、不要预加载自己的库。H.264（含 B 帧）、VP9、HEVC、AV1 都可以，YouTube 的 AV1 也是。
- **解码的帧交给 GPU**：程序问 X 服务器要一张画好的图背后的 dma-buf 时，服务器把它自己那张交回去，不再先从 CPU 拷一份——这条路上服务器不再是瓶颈。
- **不会互相卡住**：程序自己映射解码后的帧时卡不住解码器，播放器也不会先拿到解码器还没出的画面，视频不会因此冻住。

## 浏览器

- **Firefox**：视频硬解、摄像头、共享内存都正常，内容进程不再一个个消失，启动时的 VA-API 检测也过了。
- **Chrome 和 Chromium**：网页里能看到手机的摄像头和麦克风；用高通原厂驱动时 WebGL 也正常——ANGLE 会把这个 Mesa 当成高通的 GL 驱动，把两个片元输出都写成 location 0，链接失败、GPU 进程退出；这条假设现在对所有 Chromium 程序都关掉了。

## 应用

- **Steam**：一条命令装好，装的是客户端自己的二进制真正缺的那几个包（GTK 2、libnm、NSS、SDL2、lsof），所以不再出现“Failed to load steamui.so”；CS 1.6 和 Townscaper 只选 DroidDeck-Proton 就能跑。
- **微信**：登录窗口和二维码出来了——它内嵌的 Chromium 要向 X 服务器要共享内存，这个现在是真的共享内存。

## 输入

- **自然滚动**：开关改成它真正做的事的名字；手机自己那块画面以前和触摸板方向相反，现在同一个设置两边一致。
- **Mac 画面用手指**：轻点是单击，再点一下是双击，一指拖动滚动并带惯性，长按抬起是右键、长按移动是拖动，两指滚动，两指轻点也是右键。
- **一格就是 36 点**：鼠标的一格、触摸板的一格和手势的一格在 Mac 上滚一样远；Mac 自己换了分辨率时，指针也不再偏。
- **中文输入**：GTK 程序和 Chromium 用应用自己的 GTK 输入法模块，手机上拼好、整段文字送进程序；键盘布局（`xdesk keyboard layout`）记得住。

## 剪贴板

- **大段文字**：复制很长的文本时按块传，2 MB 的实测过，不再被截断。
- **图片**：手机上复制的图片到 X 程序里是 image/png。
- **桌面里的复制由桌面自己给**：在 Ubuntu 里复制的东西不再绕一圈经过手机，粘贴更快，手机忙的时候也不受影响。

## 声音

- **延迟约 30 毫秒**：Ubuntu 的声卡跟着手机实际出声的节奏走，端到端从 75–80 毫秒降到 25–35 毫秒，没有变调，也没有周期性的校正。
- **延迟会说出来**：设备在 PipeWire 里公布自己的延迟，播放器能拿它对音画。
- **缓冲不炸音**：欠载时一次加一半、最多 40 毫秒，安静两分钟退回一个周期；只有程序真的在录音时才向手机要话筒，会话重启后声音一秒内回来。

## 摄像头

- **手机摄像头就是 `/dev/video*`**：Chrome、Firefox、OBS、cheese、`ffmpeg -f v4l2` 按普通摄像头打开，不要参数。每个摄像头一个节点，按朝向命名，最高 1080p，有 720p 就先给 720p。
- 程序开始推流才打开，停了就关；桌面运行中插拔的摄像头会出现。

## Mac 共享

- **在家直连**：用 Tailscale 地址保存的 Mac，以前在同一个网络上也经 Tailscale 中转，丢包一阵一阵；现在用 Bonjour 找到家里那台（靠它固定的密钥指纹认出来），先走局域网。
- **手势和滚动**：Mac 的画面用和桌面同一套手势；自然滚动同样生效。
- **离开和回来**：一分钟没有画面就盖上黑卡，下一次点按唤回、不会点到 Mac 上；Mac 的屏幕睡了，媒体自己重连，几秒后画面回来。
- **Mac 当大屏只走网络**：USB 那条连接去掉了，现在在局域网里找到这台 Mac、在手机上选它即可。

## 稳定性

- **桌面只有一个主人**：正在启动时再打开应用不会启动第二个；停止会把整个会话结束干净（单独跑着的 SSH 留着）。
- **不会自己停**：去掉了 30 分钟空闲就结束桌面的逻辑；桌面只在你停它的时候停，崩了也不会自己重启，下一次打开应用才重来。
- **崩溃有话说**：X 服务器崩了，logcat 里有 SIGSEGV、SIGBUS 或 SIGSYS 和带符号的 tombstone，不是进程凭空消失。
- **大的东西带不走桌面**：程序要一块 GPU 放不下的尺寸、或者被自己的 seccomp 杀掉，都是这个程序自己的错（BadMatch、BadAlloc、SIGSYS），整个桌面不会跟着死。
- **一个系统一个会话**：开桌面会结束以应用方式跑的那一半，反过来也一样；不会有两个 apt、两份声音图抢同一个系统。

## 性能

- **文件操作快了两三成**：Ubuntu 程序跑在 xdesx 自己的容器层（Burrow）里，现在它会记住走过的整条路径，路径查找便宜了 20–29%；启动程序、`ls -lR`、`git status`、`tar` 这类活都快了。

## 已知限制

- **Qt、Java、SDL、Wine 程序的中文输入要自己装输入法**：xdesx 不自带。GTK 程序和 Chromium 不需要；其余的按手册装 fcitx5（`sudo apt install fcitx5 fcitx5-chinese-addons fcitx5-frontend-qt5 fcitx5-frontend-qt6`），以 `--enable-xim` 启动，只给这些程序 `QT_IM_MODULE=fcitx` 和 `XMODIFIERS=@im=fcitx`，`GTK_IM_MODULE` 留给我们。
- **Chrome 的硬解还有一次 CPU 拷贝**：帧在手机上是硬解的，但 Chrome 在 X11 上把它交给屏幕时仍然经过 CPU，所以 1080p 视频占半个核左右、偶尔掉几帧；Firefox、mpv 和 VLC 把帧交给 GPU。
- **Mac 自己的桌面（macOS 屏幕共享）**：一台 Mac 同时只允许一个连接，从输密码到第一张画面约十秒，网络一变（Wi-Fi 漫游、飞行模式、Mac 重启或睡太久）就得重连；Mac 的声音只认 AAC-ELD 48 kHz 立体声。
- **Mac 的窗口和桌面**：声音没有对口型。
- **一块屏上一次只有一个内容**：分屏、多窗口、多显示器还没做。
- **只在一台手机上验证过**：欧洲版小米 15 Ultra（Adreno 830）；Mac 应用只在一台 M4 上试过。

<!-- TODO (Claude): docs/steam.md 没有写“高通驱动上的部分 D3D11 游戏需要 DXVK 2.6.2”，所以这里先不写。Townscaper 在 2026-12-10 的实测是只选 DroidDeck-Proton 11-14.2 就能跑（D3D11 硬件加速），而它卡住时是 VK_ERROR_DEVICE_LOST；请决定要不要在这一节写 DXVK 版本，或者把这句话写进 docs/steam.md。 -->

## Desktop and windows

- **Windows that draw their own frame go fullscreen properly.** For Chrome, Electron and anything else that keeps the insets it draws its frame with, the window manager's fullscreen (Alt+F11, or the panel's window menu) now covers the whole screen instead of being cut down by those insets, with the desktop no longer showing around it. A program's own F11 works as before.
- **Window titles are clean.** Ubuntu windows no longer carry “(on xdesk)” in their title.
- **How Steam's window moves.** Its own title bar cannot be dragged on X11 — Steam's own bug, the same with any window manager. Hold Alt and drag the window, or let the window manager draw a title bar for its window class; the manual and the Steam guide say so.

## Display and external screens

- **An external screen keeps its own rate.** A 75, 90 or 144 Hz monitor used to be quantised to the phone's vsync and got 37.5, 45 or 48 frames a second; the desktop's ticks now sit on a grid of their own, so the rate asked for is the rate it runs at.
- **A screen's physical size is real.** The output reports its size in millimetres, so `xdpyinfo` and programs agree on the DPI, and the one output is marked primary, which GTK4 and Qt6 programs need.
- **One owner of the scaling.** The panel holds this display's settings and publishes them, so GTK programs no longer draw at 1× while the panel draws at the screen's scale; in landscape the panel's two ends also clear the phone's rounded corners.

## Graphics drivers

- **One Mesa.** The desktop's GL, GLES, GBM, Turnip and the video decoder are now one build and one patch series. Two Mesas used to overwrite each other's symbols and leave “program link or binary loading failed, with no info log” behind; one build cannot disagree with itself.
- **The GPU is listed once.** Turnip registers its Vulkan driver under the name Ubuntu expects, so Vulkan programs see one device.
- **The Qualcomm driver works.** Chrome, Steam's webhelper and Electron programs (VS Code, Discord) no longer lose their GPU process, windows in a vendor-driver session are no longer black, and Firefox's video is no longer green.
- Switching the Linux graphics driver in the settings offers **Restart Ubuntu** right under the choice.

## Video

- **Every program decodes in hardware.** Chrome, Chromium, Firefox, mpv, VLC, GStreamer — anything that speaks VA-API — uses the phone's decoder with no flags, no wrapper and no library of its own. H.264 (B-frames included), VP9, HEVC and AV1 all work, YouTube's AV1 too.
- **The decoded frame goes to the GPU.** When a program asks the X server for the dma-buf behind a picture it drew, it gets its own buffer back instead of a copy through the CPU — the server is no longer what stands in the way.
- **Neither side can stall the other.** A client that maps its own frames cannot hang the decoder, and a player never gets a picture the decoder has not handed over, so video does not freeze on it.

## Browsers

- **Firefox.** Video decoding in hardware, the camera, and its shared memory all work, its content processes no longer disappear one by one, and the VA-API test at startup passes.
- **Chrome and Chromium.** Web pages see the phone's camera and microphone; WebGL works on the Qualcomm driver too — ANGLE took this Mesa for Qualcomm's GL driver from the PCI identity and wrote both fragment outputs at location 0, so the shader failed to link and the GPU process exited. That assumption is now off for every Chromium program.

## Apps

- **Steam.** One command installs it, with exactly the packages the client's own binaries need (GTK 2, libnm, NSS, SDL2, lsof), so “Failed to load steamui.so” is gone; Counter-Strike 1.6 and Townscaper run with DroidDeck-Proton alone.
- **WeChat.** Its login window and QR code draw: the Chromium inside it wants shared memory from the X server, and that is real shared memory now.

## Input

- **Natural scrolling.** The switch is named after what it does, and the phone's own picture, which used to scroll the other way from the touchpad with the same setting, now agrees with it.
- **Fingers on a Mac's picture.** A tap clicks, a second tap double-clicks, one finger drags and scrolls with momentum, a long press that lifts is the right click, a long press that moves drags, two fingers scroll and a two-finger tap is a right click.
- **One notch is 36 points.** A mouse notch, a touchpad notch and a gesture scroll the same distance on a Mac, and the pointer stays where the finger is when the Mac picks a mode other than the one asked for.
- **Chinese typing.** GTK programs and Chromium compose with the phone's keyboard through the app's own GTK input method module, the finished text goes into the program, and the keyboard layout (`xdesk keyboard layout`) is remembered.

## Clipboard

- **Large text.** Long text crosses in chunks — 2 MB is checked — instead of being cut short.
- **Images.** An image copied on the phone reaches X programs as image/png.
- **A copy made in X is served by X itself**, not by a round trip through the phone: pasting is faster and does not suffer when the phone is busy.

## Sound

- **About 30 ms of latency.** Ubuntu's sound card follows the pace the phone really plays at: 25–35 ms end to end instead of 75–80, with no pitch wobble and no periodic correction.
- **The latency is reported**, so a player can line picture and sound up.
- **The buffer stops clicking.** An underrun grows it by half up to 40 ms and two quiet minutes give a period back; the microphone is asked for only while a program records, and sound is back within a second of a session restart.

## Camera

- **The phone's cameras are `/dev/video*`.** Chrome, Firefox, OBS, cheese, `ffmpeg -f v4l2` open them as ordinary webcams, with no flags. One node per camera, named by its facing, up to 1080p, 720p first where the camera has it.
- A camera opens when a program starts streaming and closes when it stops, and cameras plugged in or out while the desktop runs appear.

## Mac sharing

- **Straight over the local network at home.** A Mac saved by its Tailscale address used to stream through Tailscale even on the same network, with packets lost in bursts; Bonjour now finds the Mac at home and its fixed key fingerprint identifies it, so the LAN address is tried first.
- **Gestures and scrolling.** A Mac's picture runs the desktop's own gestures, and natural scrolling applies to it too.
- **Away and back.** With nothing drawn for a minute the last frame is covered by a black card, and the next tap or key brings it back without reaching the Mac; if the Mac's display went to sleep, its media restarts and the picture returns in a few seconds.
- **The Mac as the big screen** is network-only now: the USB path is gone, and the phone finds the Mac on the local network and is picked there.

## Stability

- **The desktop has one owner.** Opening the app again while the desktop is starting does not start a second one, and a stop ends the whole session (an SSH server running on its own stays).
- **Nothing stops it by itself.** The 30-minute idle stop is gone, a crash is not followed by a restart of its own, and the next open of the app starts the desktop again.
- **A crash says what happened.** When the X server dies, logcat has the signal — SIGSEGV, SIGBUS or SIGSYS — and a tombstone with symbols, instead of a process that vanished.
- **A big thing cannot take the desktop with it.** A window or a screen the GPU cannot hold, or a program killed by its own seccomp, is that program's error (BadMatch, BadAlloc, SIGSYS); the desktop stays up.
- **One system, one session.** Starting the desktop ends the app-style session and the other way round, so two apt writers or two sound graphs never share one system.

## Performance

- **File work is 20–30 % faster.** Ubuntu programs run in xdesx's own container layer (Burrow), which now remembers the whole path it walked, so path lookups cost 20–29 % less: starting a program, `ls -lR`, `git status` and `tar` are all quicker.

## Known limitations

- **Qt, Java, SDL and Wine programs need an input method of your own for Chinese.** xdesx ships none. GTK programs and Chromium need nothing; for the rest, the manual says to install fcitx5 (`sudo apt install fcitx5 fcitx5-chinese-addons fcitx5-frontend-qt5 fcitx5-frontend-qt6`), start it with `--enable-xim`, and give those programs `QT_IM_MODULE=fcitx` and `XMODIFIERS=@im=fcitx` while `GTK_IM_MODULE` stays ours.
- **Chrome still copies each decoded frame through the CPU.** The frame is decoded on the phone, but Chrome's own X11 path composites it on the CPU: a 1080p video costs about half a core and drops the occasional frame. Firefox, mpv and VLC hand the frame to the GPU.
- **The Mac's own desktop (macOS Screen Sharing)** allows one connection per Mac, takes about ten seconds from the password to the first picture, and ends on any network change (a Wi-Fi roam, flight mode, a Mac restart or a Mac asleep too long); its sound is understood in AAC-ELD 48 kHz stereo only.
- **Mac windows and the Mac desktop:** the sound plays without lip sync.
- **One content on one screen at a time.** Split screen, several windows and multiple displays are not here yet.
- **Tested on one phone.** The European Xiaomi 15 Ultra (Adreno 830), and the Mac app on one M4 Mac.

<!-- TODO (Claude): docs/steam.md does not say that some D3D11 games on the Qualcomm driver need DXVK 2.6.2, so this note does not either. Townscaper ran on 2026-12-10 with DroidDeck-Proton 11-14.2 alone (D3D11, GPU-accelerated) and its hang is a VK_ERROR_DEVICE_LOST; decide whether to state a DXVK version here, or write it into docs/steam.md. -->
