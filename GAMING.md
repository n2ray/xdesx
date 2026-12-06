# 游戏直通（GAMING.md）

状态：v1 已实现，随 0.6.0-beta.3 发布（2026-11-15）；§5 的关键实验先在 15 Ultra 上手动做通了（见 §6）。碰手机就退出直通（用户定）。来源：用户发现的用法——外屏开手机上的 GeForce NOW，蓝牙手柄玩游戏很流畅，无线投到投影机的接收端也没问题；但实体键盘和鼠标进不了 GeForce NOW。
相关：INPUT.md §7（键鼠归属）、§15（手柄原本不在范围内）、SHORTCUTS.md（Ctrl+Alt+G）。

## 1. 目标

手机 + 外屏（或无线投到接收端）当一台游戏主机：云游戏（GeForce NOW、Steam Link、Moonlight……）和本地游戏在外屏上全屏，**手柄、实体键盘、鼠标都能直接玩**，鼠标是游戏要的那种「捕获的相对移动」。

## 2. 现在为什么不行

- 外屏上是安卓应用时，键鼠「在外屏」的意思是：注入服务独占实体键鼠（EvdevReader 的 EVIOCGRAB），再用 `injectInputEvent` 把模拟的事件送进外屏（绝对坐标的悬停、点按、触摸）。
- GeForce NOW 要的是**真实鼠标的事件**（实测它没开指针捕获，直接读真实事件里的相对移动）。XDesk 注入的是模拟事件，它不认，所以「键鼠模式」在它里面完全无用。（最初猜是指针捕获，§6 的实测更正了。）
- 触控模式能点、能按住拖动，是因为我们注入的触摸它认。
- 手柄从来没被抓，安卓直接送给前台应用，所以一直好用。

## 3. 做法：游戏直通（原生直通）

- **Ctrl+Alt+G** 打开 / 关上，只在外屏上是安卓应用时有效（G = game）。
- **打开时：**
  - 注入服务放开对实体键鼠的独占（EVIOCGRAB 交还），XDesk 不再转发它们；
  - 把外屏设成系统的顶层焦点显示器（`focusDisplay`），实体键盘的按键由 Android 直接送给外屏上的应用；
  - 鼠标由 Android 直接送到外屏，应用自己请求指针捕获，拿到原始相对移动；
  - XDesk 的光标藏起来，外屏角上短暂提示「游戏直通：Ctrl+Alt+G 退出」。
- **退出：** 注入服务继续**只读不抓**地读键盘（不再独占），只为听 Ctrl+Alt+G；游戏也会收到这组键，一般无害。退出后重新抓取，恢复原来的键鼠模式。
- **直通期间：** 推底边开 Dock、推角开通知、Ctrl+Alt+M/N 都不工作（键鼠不经过 XDesk）；只有 Ctrl+Alt+G 能退出。外屏内容换了（应用退出、被切走）就自动退出直通。
- **不自动进入**（用户 2026-11-15 定）：只用 Ctrl+Alt+G。beta.3 曾让 GeForce NOW、Steam Link、Moonlight 上外屏时自动进入，结果和「碰手机退出」打架：碰手机退出后键鼠回到外屏，应用换了页面（GeForce NOW 从商店页到游戏页）又被当成新应用，于是马上又自动进去，要按两次才真正进入。已删掉。
- **接收端：** 键鼠插在接收端（平板、电脑接收器）上时做不到：转发过来的只能是模拟注入，变不成捕获事件。直通要求键鼠连在手机上（蓝牙或 USB）。画面经无线投给投影机这条路不受影响（用户实测可以）。

## 4. 手柄

INPUT.md §15 写着「手柄不在范围内」，指的是 XDesk 不转发手柄。实际上手柄不经过 XDesk，Android 直接给前台应用，外屏上的游戏能用；这一条改成「手柄不经过 XDesk，由 Android 直接交给外屏上有焦点的应用」。

## 5. 先做的实验（HyperOS，15 Ultra）

1. 放开抓取、`focusDisplay(外屏)` 以后，实体键盘的键是不是进外屏上的 GeForce NOW？
2. 鼠标：Android 会不会把实体鼠标送到外屏（之前 HyperOS 小窗模式下外屏上看不到系统指针）；GeForce NOW 在外屏上请求指针捕获能不能成功、收到相对移动。
3. 只读不抓地读 evdev 时能不能可靠听到 Ctrl+Alt+G。
4. XDesk 手机上的窗口还在时，焦点会不会被抢回手机。
5. Steam Link、Moonlight 是不是同样。

实验 2 不行的话（HyperOS 不把鼠标送到外屏），退路是用 Android 的输入端口关联把鼠标绑到外屏（`InputManager` 的显示器端口关联，要 shell 权限）。XDesk 自己在外屏上抓指针再转发不是出路：转发出去的仍是模拟事件，变不成游戏要的捕获事件。

## 6. 手动实验结果（2026-11-15，15 Ultra，HyperOS 3，GeForce NOW 串流中）

做法：没写代码，用现有的功能拼出来。
1. 外屏上开 GeForce NOW（XDesk 起的安卓应用会话），进到串流画面（`com.nvidia.gsPlayer.RemoteVideo`）。
2. Ctrl+Alt+M 把键鼠交还给手机，或者干脆离开 XDesk（XDesk 不在前台时本来就交还）：注入服务不再独占键鼠。
3. 用 shell 在外屏角上点一下（`input -d 17 tap 4 4`），系统的顶层焦点显示器变成外屏（`mTopFocusedDisplayId=17`，焦点窗口是 RemoteVideo）。

结果：**实体键盘和鼠标都能直接玩，用户说「非常顺畅」。**
- 键盘：焦点在外屏，Android 直接送给 GeForce NOW。
- 鼠标：系统鼠标仍绑在手机屏（`dumpsys input` 的 `Pointer Display ID: 0`），也**没有**指针捕获（`Pointer Capture: Disabled`），可 GeForce NOW 照样收到真实鼠标的移动和按键。所以 §5 实验 2 担心的「鼠标到不了外屏」对它不是问题；不保证别的游戏也这样（要指针捕获的游戏可能还需要鼠标在外屏）。
- 手柄一直可用。

顺带发现的坑：
- 键鼠交还给手机、但手机上的 XDesk 窗口还在前台又没有焦点窗口时，实体键盘的按键送到 XDesk，5 秒没人收，系统报「XDesk 无响应」（`Input dispatching timed out (Application does not have a focused window)`），XDesk 本身是空闲的。直通时要么让焦点明确在外屏，要么手机上的 XDesk 窗口能收下这些键。
- 一碰手机屏，焦点就回手机，键盘跟着回去。

所以实现可以很小：Ctrl+Alt+G = 注入服务放开独占（继续只读听 Ctrl+Alt+G）+ `focusDisplay(外屏)` + 藏起 XDesk 的光标；退出 = 重新独占 + 恢复。§3 的设计不变，只是不依赖指针捕获。

## 7. Ubuntu 全屏游戏插帧（2026-12-06）

用的是 n2ray/adreno-framegen（v0.2.0，在 `lorie/src/main/cpp/lorie/adreno-framegen/`，只从测过的 tag 复制，不在这里改）。高通的 `GL_QCOM_motion_estimation` 估算运动，库按前后两张真帧生成中间帧。目的是降温：游戏只渲染一半的帧，屏幕上的帧率不变。

- **开关：** 设置 › 显示 ›「插帧（全屏游戏）」，全局一个，默认关。只在渲染器的 GLES 3 上下文有这个扩展时才显示（`LorieView.framegenSupported()`，面板状态行最后一个数字是 -1 / 0 / 1）。
- **什么时候生效：** 渲染器在共享状态里写 `framegenAllowed`（开关打开、GPU 支持、没有失败过）。X 每个 tick 看最上面那个接受输入的窗口是不是盖满整个屏，看的时候跳过菜单和提示（override-redirect、比屏小），也跳过合成器的 overlay（它不接受输入）。屏幕刷新率要不低于 50 Hz。三个条件都满足时：
  - X 的 vblank 每两个刷新才走一格，`_XDESX_FRAME_CAP` 也降到一半，不等 vblank 的 Vulkan 程序同样被 xdesx 的层限住；
  - X 把刷新周期写进 `framegenPeriodNs`。
  - 例：帧率上限 60 → 游戏 30 → 屏幕 60。
- **渲染器：**
  - 把根窗口拷到两张 RGBA8 纹理里轮流用，调用 `afg_process`；
  - 先显示中间帧，再用 `eglPresentationTimeANDROID` 把真帧排到一个刷新周期之后；
  - 光标两帧里都画，不参与插帧；
  - 两张真帧之间隔了 6 个刷新以上（暂停、刚开始），就把历史清掉重来；
  - 库失败一次，这个进程里就不再用，X 回到全速。
- **代价：** 操作延迟大约多一张真帧（30 帧时约 33 ms）。全屏期间光标跟着 X 的节拍，也是半频。
- **可调：** `debug.xdesx.framegen.scale=1|2` 决定运动估算用的亮度图的缩小倍数。默认超过 720p 用 2。
- **要测的：**
  - 用 town 测：上限 60，开和关两种情况下的 SoC 温度和画面帧率；
  - 竖屏和横屏手机、外接屏各测一遍（DISPLAY 的交接矩阵）；
  - 全屏进出时 X 的节拍有没有跟着切换（logcat 里的 `frame generation on/off`）。
