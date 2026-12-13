# xdesx 1.0 候选版独立审计交接

**rc.9 已覆盖安装。默认系统仍是 core 40、xdesk23。xdesk26 已完成独立验证，高通短视频仍有 FAIL，暂不放行 1.0。** 跨端图片不列入 1.0。下文 rc.7 的限制及历史测试结果保留作为对照。

- 工作区 /Volumes/T2/Projects/xdesx-wt/audit-rc7，分支 `audit/rc7`，基线 `eb1273d9a614d6d871475505959d085906f0118a`。
- 最后一个代码提交 `bb78e201a23c9be9a7dc63840549fe717f8eb566`。其后仅提交本文件。含文档的交接 SHA 用 `git rev-parse audit/rc7` 读取，文档不能嵌入自身提交哈希。评审用 `git log --reverse --oneline eb1273d9..audit/rc7`。
- 表中每行对应一个修复提交，另有实验和范围调整各一项，列于表后。位置均基于 eb1273d9。A 为 `lorie-app/src/main/assets/linux`，J 为 `lorie-app/src/main/java/com/termux/x11`，C 为 `lorie/src/main/cpp/lorie`，V 为 `lorie/src/main/java/com/termux/x11`，T 为 `linux/check`，R 为 J 下的 `screenshare`。置信度指代码路径，手机结果另验。

## 当前 1.0 范围（优先于下方历史计划）

负责人决定 Steam 和游戏在 1.0 后单独推进。1.0 聚焦浏览器、视频和桌面稳定性。e41a0f42 将 all.sh 调整为 18 个领域，保留透明合成、自绘标题栏、拖动缩放、全屏、Vulkan 呈现和 zink。取消 Steam 客户端、登录及游戏实测要求，DXVK、Proton 专用扩展留给独立脚本。保留 HyperOS 游戏加速的测试前提，它影响视频性能。历史 19 项结果原样保留，不能据此签新版验收。

文案分支 stream/notes10（0d6cbd28）仍有旧范围。已在本地 build/audit/notes10-scope.patch 生成该版本的双语 README 及发布说明修订，已在副本试应用。整合前检查分支变动，处理 README 重叠部分并保留游戏加速说明，避免旧安装指引和支持承诺重新进入发布文案。未改动文案工作树。

## 全链路复核，2026-12-13 09:14

**应在 1.0 前修，确定**。基线 linux/packages/xdesk-core/usr/lib/xdesk/xdesk-gpu:55–62,103–106 的成功记录遗漏 libgallium、VA 驱动入口和 Turnip 清单。单独移走任一文件，重跑仍报成功，可能丢失硬解或图形功能。已修订 ../release-1.0/after-publication-core41.patch，保留原 core 40 和 NEED。发布时必须使用这个新版补丁，弃用 ../rc9/mesa26 内的旧版。重新构建 ARM64 预备包后，四种缺件均可从本地缓存恢复。无缓存且离线时仍需联网重试。完整证据和验证限制见 ../release-1.0/chain-audit/README.md。

本轮核对 rc.9 签名、Burrow、GPU 包、清单、apt 公钥及真机脚本、进程和 SSH 配置。Java、三个原生单元、会话、音频、文字输入和共享桌面 JVM 测试通过。未重装手机，未公开发布。仍需按下方顺序在 Mesa 公开后应用新版补丁，重跑 core 41 CI、最终全新安装、双驱动和人工验收。

## 1.0 发布准备，2026-12-13 09:02

高通原厂驱动使用 xdesk26 CI 原包，独立 Chrome 配置运行 10 对 15 秒 1080p60 测试。只隔离 Mesa 磁盘着色器缓存。冷组均为 0 命中 4 未命中，热组均为 4 命中 0 未命中。平均掉 7.2 和 6.8 帧，中位数均 7，最大均 10，各有 2/10 超过 1%。共 17951 帧掉 140，首秒占 132。未复现上轮 34/881，未证实缓存是主因，未改默认值。仍有四次超标，需保留已知限制并由负责人决定是否接受。

../release-1.0/ 已备齐原包、校验、core 41 联动补丁、双语发布说明与下载链接补丁、预检脚本和 video/results.csv。两份补丁在同一临时副本通过本地检查。公开 Mesa URL 返回 404，公开 core 40，未公开发布或安装新版本。终端启动文件与原备份相同，手机已切回 ChatGPT。

## rc.9 后续验证，2026-12-13 上午

**仍不放行 1.0。** 当前手机系统仍为 rc.9、core 40、xdesk23。下述 xdesk26 为进程级临时测试，未更换手机系统库。交付目录为 ../rc9/validation/mesa26 和 ../rc9/mesa26。后者的联动补丁取代旧的 xdesk25 预案。

- **应在 1.0 前修，确定，2a4684b7 已修。** 基线 `linux/hwvideo/mesa-patches/zink-ahb-session-socket.patch:266,294,309,411`。共享缓冲区服务单线程读请求，收到部分数据后对方停顿会卡住后续导入，写回时对方退出可能让默认处理 SIGPIPE 的进程退出。ARM64 直接编译原文件验证，旧版下一请求 3 秒超时，断开用例退出 141。xdesk26 给已接收连接设置每次收发 100 毫秒超时，仅服务线程屏蔽 SIGPIPE，客户端发送使用 MSG_NOSIGNAL。修复后两个用例都通过，前者约 102 毫秒。未在手机复现进程被信号终止。33 个补丁从锁定源码依次应用成功。手机上本地重编 libgallium 配合 xdesk25 其余库，原厂驱动 8 轮共 14 路播放，434 次注册和释放，0 表满，0 GPU 进程退出。未重复多小时长测。
- **阻断上线，确定。** 高通原厂驱动首秒掉帧。xdesk26 同一台手机三次完整视频验收为 9/897、10/898、9/898，均超过 1%。bb78e201 为 `linux/hwvideo/phone-check.sh` 和 `t.html` 加首秒诊断，优先使用同版本页面，不覆盖已有文件。实测 1002 毫秒时 59 帧掉 10 帧，结束时 897 帧掉 10 帧，仍判 FAIL。mpv 硬解及本进程和跨进程帧导入通过。
- 独立解码计时服务三次硬解由启动至首帧发送约 98、65、49 毫秒，不代表默认服务的耗时。原生服务与 xdesk25 的 36 次独立浏览器启动，4 秒内所有掉帧均出现在首秒。按 6、8、8、6 再反序比较，队列深度 6 和 8 各 18 次，平均掉 6.61 和 6.67 帧，未改变默认值。首秒时间分布不能区分浏览器自身和图形提交的开销。
- 本地 xdesk26 另做 16 次 4 秒交替测试，GALLIUM_THREAD=1 和 0 平均掉 7.25、6.50 帧，范围 5–11 和 3–9。样本不足以改动通用桌面调度。手机已切回 ChatGPT，长亮保留，终端 .bashrc 与备份一致。
- [linux-apt CI 49070876885](https://github.com/n2ray/xdesx/actions/runs/49070876885) 基于 2a4684b7。xdesk26 原包 SHA256 为 `a998234a07401dff274aedd690d34e31c413d766c8b491d12d968e4770aebc7a`。独立副本中，core 41 联动补丁可应用，NEED=41，Ubuntu ARM64 构包及禁网缓存测试通过，覆盖损坏缓存拒绝、正确解包、驱动文件一致和重复运行。公开仓库与本分支实际 NEED 都是 40。待负责人协调 Claude 发布 Mesa、匿名复核下载后才能应用联动补丁并重跑 CI。公开 apt 单独授权，之后再构建测试 APK、重跑双驱动和全新安装。未发布 Mesa、apt 或 APK。
- CI 原包的 libgallium 与本地重编文件哈希不同，手机另外解包核对并复测。三次依次为 34/881、8/899、8/898，其中首秒 26、8、7 帧，之后 8、0、1 帧。首轮超标，后两次通过，不能判断是冷缓存、调度还是首次初始化。建议下一轮比较同一库独立 Mesa 缓存目录的首次和再次播放，分开记录合成与解码等待。不要清理用户已有缓存。

## rc.9 夜间交接，2026-12-13（历史记录）

交付目录 `/Volumes/T2/Projects/xdesx-wt/rc9/`，详见 README.md 和 validation/。签名 APK 来自 e59b32d9，[CI 49041921445](https://github.com/n2ray/xdesx/actions/runs/49041921445) 的 publish 跳过。SHA256SUMS 及与 rc.8 相同的签名已核，覆盖安装后确认 11000009。未卸载、重置或发布。默认系统 18 领域自动断言通过，仍有人工项。host.sh --soak 60 记录 9 通过、0 失败、2 未确认。亮屏后台一小时桌面仍 RUNNING，RSS 468 → 310 MB。按要求保持亮屏，超时 86400000 → 2147483647 ms，充电长亮 0 → 7。终端钩子已清除。通知权限、Android 向 X 粘贴、关闭 SSH 换网、熄屏和人工画面等未确认。

- xdesk23 同屏三路 1080p60 实测 29 次表满、3 路解码失败、Chrome GPU 进程退出。xdesk24 消除表满，但 196 轮长测出现两次 GPU 退出。三路同时关闭诊断在第 27 轮后复现 SIGSEGV。故障栈 vlVaEndPicture → vl_compositor_gfx_render → fd_draw_vbo → batch_draw_tracking，xdesk24 libgallium 偏移 0xab952c。多路 VA 处理共享 pipe，深度状态只在创建时绑定，销毁后可能继续使用。
- adf91864 修正缩放验收窗口继承历史尺寸的假失败，同屏 9 次实测旧探针失败 6 次，改后 9 次全部通过。25750132 修复崩溃诊断输出长度越界，ARM64 GCC -Werror 通过。515b2fa3 每次绘制绑定所属合成器的深度状态，销毁前解除绑定。仅脚本及 Mesa 改动，无新 APK 代码。
- xdesk25 本地 ARM64 构建三路反复关闭 92 轮，0 GPU 退出。[CI 49047064466](https://github.com/n2ray/xdesx/actions/runs/49047064466) 完成，xdesk25 SHA256 为 c6623ae80e411a07c8dc4b7a2b5e7d317344b996b845bfcdcb7244bcd00eb6f0。高通 196 轮 343 次播放，GPU 退出、播放错误、表满均为 0，10633 个注册对应同数释放。每轮前 1.8 秒以外 123484 帧掉 4 帧。Turnip 进程级 18 领域自动断言通过，掉 2/898。高通完整验收仅视频 FAIL，掉 15/897、11/898，独立复测掉 5/897、9/897、11/897。全程 ≤1% 的标准保持不变。
- 未切换系统驱动，候选库限测试进程。手机终端 `~/cbt/rc9-night/with-mesa25 mpv --hwdec=vaapi ~/cbt/v.mp4` 已验证 VA-API。core 41 联动补丁仅在交付目录，未改已发布依赖。离线 ARM64 预备包测试通过损坏缓存拒绝、正确缓存解包与幂等复跑。待高通短视频达标，负责人协调 Mesa 发布并验证公开下载 → 更新 core/NEED、跑 CI、获授权后发布 apt → 核实公开版本再建 APK。必须补全新安装和真实双会话验收。

## rc.9 前的稳定性修复（本地，未推送、未构建 APK）

- 9022731a 按负责人决定，设置页重置清空 home，删除 Ubuntu 不再静默外拷。两项操作先提示自行备份。修正手册和验收说明，初始化 home、清除旧 home、删除系统失败会报错。两条提示的简中、繁中和英文键值匹配，install-check.sh 通过 bash -n。adb --reset 保留 home，不能证明设置页清空语义。只在一次性测试环境检查重置/删除、空间不足和共享目录保留，未动用户手机数据。
- 98f0d381 让普通 Ubuntu 会话与 SSH 共用后台网络监听，串行更新 DNS、路由偏好及代理文件。离线 Java 编译通过，DesktopState 415、SessionProcesses 29 项通过。build/audit/net-test.py 在主机抽取实际监听方法模拟注册失败、两种退出顺序、过期回调和重新启动。需实机在 SSH 关闭和开启两种状态下切换 Wi-Fi、移动网络和 VPN，5 秒内检查 resolv.conf 和 getent。已运行程序的代理环境变量不会随文件变化。
- e69f07e7 为 Mesa xdesk24 候选修复 AHB 注册、别名和销毁。锁定源码 b84f02a451 上全部 31 个补丁按序应用成功。build/audit/ahb-test.py 用实际注册、查询、销毁和部分分配代码，模拟 fd、锁、驱动及引用计数，clang ASan/UBSan 下两轮各 300 个同时存活的 RGB 请求。旧版每轮 236 个无映射且未释放，新版接收 256，44 个退回调用方，未映射的成功返回与未释放计数均为 0。双 inode 命中由 1/2 到 2/2。NV12 正常和强制无所有权槽均释放两平面并销毁一次。未模拟真实 dma-buf 回退能否显示，也未证明浏览器一定达到此并发量。主机实验脚本在本工作树忽略目录内。
- 下一步由负责人安排候选 Mesa 构建，先测高通多路视频打开、关闭、循环切换和 GPU 进程内存回落，再回归 Turnip。未编译完整 Mesa，未发布。xdesk-gpu 仍锁定 xdesk23，不可把 APK 升级视作 Mesa 升级。验证后依照 The one Mesa 顺序发布、更新哈希和 core/NEED。Chrome 首秒掉帧仍独立跟踪。

## rc.8 高通原厂 Chrome 159 播放启动对照，2026-12-13

同一浏览器进程两次创建播放器，三组首次 / 再次播放首秒掉帧 15/5、7/8、7/7。第二组请求 tracing，未生成 timing.json，不能直接分摊 GPU 或解码耗时。详见 build/audit/rc8/fresh/startup/paired.md。

另以相同 1080p60 H.264 本地文件做四对独立临时配置，顺序 AB BA BA AB。A 页面就绪后立即进入测试，B 等 10 秒，再执行相同的 WebGL 初始化、编码支持查询、创建播放器和播放。每次观察 4 秒。以下首帧指请求播放到首次视频帧回调，不是点击图标到画面上屏。CPU 为每 100 ms 读取 Chrome 进程组 /proc 累计时间的估计值，100% 表示一颗逻辑核，不含 X 服务和 Android 解码服务。

|组别|四次掉帧|首帧回调中位数|播放首秒 CPU 中位数|
|---|---|---|---|
|A 立即|6、7、5、19|127.5 ms|103.3%|
|B 等 10 秒|4、6、5、5|98.5 ms|80.7%|

全部在首秒采样前掉帧。B 播放前一秒 CPU 中位数为 10%，仍掉 4–6 帧。第 7 次 A 从进程拉起到页面就绪 269 ms，属于常见范围。页面就绪后仅 33 ms 发起播放，另外三次 A 为 308–425 ms。第 7 次请求播放后 119 ms 报 playing，293 ms 首次帧回调时已掉 11 帧，294 ms 报 waiting。解码服务从连接到格式通知用时 53 ms。启动任务重叠可能放大掉帧，不能据此锁定 CPU、解码或合成。8 次都记录到 64 次 AHB 查找命中。证据在 build/audit/rc8/fresh/idle/。本次诊断不替代 15 秒验收，不人为延迟播放。

### 高通 VA-API 与解码服务对照，2026-12-13

- 8 次隔离配置，等待 10 秒后播放 4 秒，默认 NV12 AHB 与仅该进程 XDESK_VA_AHB_NV12=0 按 AB BA BA AB 对比。首秒掉帧分别为 4/5/5/7 和 5/4/2/8，各胜两对。每次 17 个 RGB 注册、64 次 AHB 查找命中、解码服务有输出。NV12 平面注册由 14 降至 0，没有稳定收益，保留原路径。
- 无 Chrome 的 DRM 探针中，首次 RGB 表面导出耗时 25–54 ms，第二个不到 1 ms。先触碰 NV12 则首次开销转到 NV12，vaDeriveImage 拒绝映射，后续转换仅测时序，不签画面。另六次分离库加载，预加载组首次导出中位数降至 11.3 ms，加回加载时间共 26.8 ms，原组 28.0 ms。真实 Chrome 两次 libva 跟踪里首次 vaSyncSurface 返回到 vaExportSurfaceHandle 返回的间隔仅约 1.7/1.9 ms，不能直接套用独立进程的收益。
- 两次浏览器跟踪，解码服务连接到格式通知用时 189/53 ms，首次 VideoProc 的 vaUnmapBuffer 返回到 vaRenderPicture 返回间隔为 179/48 ms。Mesa 在此路径等待生产者同步，二者可能重叠，不能叠加或直接归因。首秒掉 20/6 帧，4 秒时 23/6 帧。开启 LIBVA_TRACE 可能影响性能，两轮只用于定位。禁止用取消同步来掩盖等待，可能读到上帧或绿帧。
- 本地证据 build/audit/rc8/fresh/planes/。codec/startup-timing.patch 基于 termux-va faf10039dfc41756d16139926d323374811a322a，NDK 29 ARM64 编译通过。仅诊断副本，未接入 CI、未装机。下一轮测准备、创建、配置、启动各阶段时长和首次入队、首次输出、首帧交付的相对时间，确认瓶颈后再改通用层。

## rc.8 全新安装与双驱动复验，2026-12-12

负责人卸载后，确认旧包不存在，使用与下节相同的签名 APK 全新安装。原生桌面可在 Ubuntu 安装前独立启动，SSH 默认关闭。23:14:18 开始装 Ubuntu，23:16:34 完成。416 MiB 镜像通过校验，解包约 6 秒。仅刷新项目源时缺 libllvm22，自动刷新全部源后从 core 12 升到 40。507 包、dpkg 无损坏或待处理日志、Mesa 固定为 xdesk23。SSH 公钥登录后核对中文 locale、仓库候选版本、DNS、共享目录和三个 Mesa 文件记录。实测启用后的 SSH 监听所有地址，未验证仅本机模式。

经授权安装 Chrome 159、Firefox 162 和验收依赖，新增 171 包、升级 10 包、删除 0 包。dpkg --audit 和 apt-get check 正常。未安装 Steam。桌面终端运行构建时的 all.sh，未使用后续修复，证据在 build/audit/rc8/fresh/。

|驱动|PASS / MANUAL / FAIL|Chrome H.264 实播|失败领域|
|---|---|---|---|
|Turnip|3 / 15 / 1|0 / 898|Steam|
|高通原厂|3 / 14 / 2|11 / 898（1.22%）|视频、Steam|

高通 zink Vulkan 1.3，31 个 AHB 表面。第 5、10、15 秒累计掉帧为 10/299、10/599、11/898，未达到 1% 标准。两种驱动均通过 2 MiB X 内 INCR，显式麦克风连接通过，但默认输入均为 xdesk.monitor，旧脚本仅记 NOTE。未证明跨端大文本或所有编码的实播均通过。

高通原厂追加三次独立 Chrome 配置启动，使用同一 1080p60 H.264 视频、增加分段计数的页面，见 fresh/replay/frames。三次 1 秒采样累计掉帧 9、5、6，15 秒分别为 9/888、5/897、6/897。20 帧全部在首秒采样前丢失，包括循环回跳在内的后续播放未新增掉帧。每次 AHB 查找均命中 64 次，未检测到 GPU 进程退出。三次定时结束（timeout 124），脚本返回 0，.bashrc 已恢复。此为诊断样本，不覆盖原始 all.sh 失败，不放宽 1% 标准。下一步拆分首帧解码、AHB 导入和呈现耗时，暂不归因。

以下修复尚未装机，下一版需复验。

- c039a9d4：首次安装时 files/linux 尚不存在，StatFs 报 ENOENT 并跳过空间检查。改查父目录，区分空间为零和未知，模拟 10 项通过。
- 714f8794：首装脚本检查新系统的面板、包、驱动与空间预检。12 项模拟通过，重放本次日志可检出错误的 0 MB。
- 7917ec28：在选择默认输入前启动 xdesk-audiod。模拟验证首次选择与已有偏好，修正无保存偏好时的验收判定。

## rc.8 覆盖升级实测，2026-12-12

- 经负责人授权推送 `audit/rc7`，构建 SHA `930f377a4a9b54b0d854ffb293ce3e211da89c32`。[Linux CI](https://github.com/n2ray/xdesx/actions/runs/49028351488) 的新系统和旧镜像测试均通过。[签名 APK](https://github.com/n2ray/xdesx/actions/runs/49029221706) 使用 publish=false，publish 任务已跳过。core、NEED、已发布 core 均为 40。没有发布 apt、Mesa 或正式 APK。
- 本机 `../rc8/xdesx.apk`，SHA256 `47c522131f083834281f89e58790fd81bae80cc80ab2f98e12a75b11174853bf`。签名与 rc.7 一致。已用 adb install -r 覆盖安装，手机包回读摘要一致，版本 1.0.0-rc.8（11000008）。保留原 Ubuntu、SSH 和设置。未做卸载或全新安装。Burrow 符合 lock。高通 GPU 包摘要 `bbe499dd3722b816029f8234fee7342fafc8dbade72fd93eae4d0411e93c2704` 与 APK 内 ID 及来宾系统 .ready 路径匹配。
- 在 `~/cbt/rc8-930f377a` 部署来自构建 SHA 的 linux/check 和 linux/hwvideo，25 个测试依赖均已具备。高通原厂渲染器 Adreno 830，all.sh 共 19 项，3 PASS、15 MANUAL、1 FAIL。Chrome H.264 掉 8/897（0.89%），通过单轮门槛，仍需多轮判断启动丢帧。2 MiB 文本双向 INCR、超时取消、属性复用和 Steam UI 通用窗口测试通过。Steam 客户端、启动器和部分依赖未安装，未执行游戏验收。
- 负责人切到 Turnip 并重启 Ubuntu 后，桌面 glxinfo 确认 zink Vulkan 1.4、Adreno 830v1 MESA_TURNIP。Turnip 的 all.sh 同为 3 PASS、15 MANUAL、1 FAIL，仅 Steam 失败。Chrome H.264 掉 1/897（0.11%），2 MiB 双向 INCR 和取消测试通过。两次 all.sh 在主机报告生成前运行，保留原始结果，不把主机结果重复计入。两次脚本均恢复了原终端配置。
- 主机执行 `XDESK_NO_SCREEN_OFF=1` 的 host.sh，未做卸载重装、长测或 --macshare 专项。退出 0，报告 8 PASS、0 FAIL、2 NOTE，另留 13 项人工判断。强停后没有残留，一次重开 4 秒恢复桌面，只有一套 X、窗口管理器和面板。X 退出后 1 秒报告停止，30 秒后未自行重启。系统通知访问未授权。Android → X 剪贴板未判定，实测 SSH 内 `DISPLAY=:19 xdpyinfo` 无法连接，不能据 SSH 下 xclip 的空结果判断剪贴板桥失败。仍需桌面终端实测。设备与本机 host-report 摘要一致。
- 切驱动只重启 Ubuntu 时，SSH 守护进程仍保留高通启动环境，新 SSH 登录也报告 XDESK_VENDOR_VULKAN=1。桌面终端同时为 Turnip。host.sh 完整重启后，新 SSH 登录也已变为 Turnip。见 J/XdesxLinux.java:351–354、J/BuiltinLinux.java:1625、A/xdesk-sshd:59–66。保留 SSH 会话是已有行为，验收必须从桌面读取实际渲染器，不凭 SSH 的变量判定。
- 负责人在 rc.8 反馈 macOS 原生共享开声拖窗延迟明显改善。共享日志一次有声采样的 rtpToSubmitMs=2，断开时 50174 个视频包均通过认证，gaps=5、queue_drops=0、decoder_drops=0。该次音频 lost=51、underruns=8，后续需复测声音是否中断及松手后的口型同步。不能将单次采样当作端到端延迟，也未代签完整 Mac 验收。
- 本机证据目录 `build/audit/rc8/` 包括 vendor.log、turnip.log、host.log、host/host-report 和 rc8-drag.log。未安装 Steam、依赖包或游戏，未熄屏。覆盖升级当时尚缺无缓存首装、长测和人工签字，后续首装结果见上。

## 问题与修复提交

|级别|位置|问题与触发条件|后果|处理与验收|置信度|
|---|---|---|---|---|---|
|阻断上线|T/host.sh:42,52,119–122,265，T/lifecycle-check.sh:43，T/install-check.sh:20|传 --serial 时子脚本仍可取旧环境或默认设备|接了多台手机时可能重启错误设备，--install 还会卸载应用并丢数据|7bff67ed 导出最终序列号。仅用假 adb 测冲突值，确认父子同一目标|确定|
|应在 1.0 前修|J/BuiltinLinux.java:386–395,416–440,499–500|缓存 rootfs 被等长替换或损坏后，旧摘要旁文件仍可命中|解包错误镜像或反复失败|6679c348 去掉旁文件，复用前重算哈希。隔离测试镜像改一字节，应拒绝复用，重新下载|确定|
|应在 1.0 前修|A/xdesk-update:118–127|未完成安装且 xdesk-gpu 缺失或无执行位时跳过检查|首装可被误记成功，缺 Mesa|99573939 统一失败出口，未完成时退出 5，已完成保留离线启动。隔离测试见下|确定|
|应在 1.0 前修|C/clipboard.c:692–699,810–835,965–1011，C/activity.cpp:554，C/cmdentrypoint.cpp:573,658，V/LorieView.java:957–1000|多个粘贴等待同一手机内容时无回包编号，切换 owner 后旧响应可能处理新请求，分配失败时有重入风险|串贴、覆盖 X 新副本、等待不结束|ccef5e03 批量等待、序号匹配，失主或超时失败，回主线程确认连接。真机按下文交错验证|很可能|
|应在 1.0 前修|C/clipboard.c:494,716–746,779–784,846|INCR 首次通知后不删除属性就没有计时，复用属性给短文本或 TARGETS 时旧发送仍活跃|耗尽 128 MiB 发送额度或属性被旧块覆盖|7f221a46 从首次通知计时，复用即撤销旧传输，失败释放。真机验证 10 秒回收|确定|
|应在 1.0 前修|A/xdesk-session:6–22,229–231,307，A/xdesx-region:15–22|生成 locale 并发、命令假成功或后续会话重读失败配置|首装语言错误，用户与音频会话丢掉 C.UTF-8 回退|50e25762 同一文件加锁并复核 locale -a，失败不写默认，传递实际可用语言|确定|
|应在 1.0 前修|T/host.sh:66,208–212,225–239|管道隐藏 adb 错误，日志不可读仍可能通过，粘贴错误时输出旧文本|误判和隐私泄露|6e8cf82f 保留退出状态，来宾端逐字节比对，仅回传判定。假 adb/SSH 验证|确定|
|应在 1.0 前修|T/clipboard-check.sh:148|并发复制导致短文本不匹配时输出前 40 字节|私人文本进入持久验收日志|7d890005 改为固定错误消息，保留 cmp 和 FAIL|确定|
|应在 1.0 前修|T/all.sh:93,104,111|dpkg -s 可接受残留配置和未配置包，工具命令存在也不保证开发头可用|探针编译失败被算成产品错误|83ea97b3 查询 installed 并在 apt 后复核，未就绪停在 tools|确定|
|应在 1.0 前修|T/browsers-check.sh:30–34，T/media-check.sh:251,257，T/window-check.sh:52，linux/hwvideo/phone-check.sh:273,336|单跑检查时仅装了 Chrome 包装器也会选中|全新机错误归因到浏览器、窗口或硬解|8ed4e068 核实 /opt/google/chrome/google-chrome，保留原来允许的回退。浏览器安装前后单跑对照|确定|
|应在 1.0 前修|linux/test-xdesk-core.sh:173–177,184,196–198,204|版本通配遗漏 xdesk23|发布测试漏掉两条 VA 驱动链接|57c6d3a3 每个已发布构建都核实统一 Mesa 和真实链接目标，实物及缺库对照通过|确定|
|应在 1.0 前修|J/ShareHub.java:112–127,172–195，J/WirelessDisplay.java:1252，J/mac/MacClient.java:2908–2947|排队后关闭同步或断开连接，旧任务仍可能发送或写入文本|隐私和剪贴板覆盖|17e5572e 交付前复核开关与注册，保留退订。JVM 模拟 7 种情形，仍需真机两端复验。不撤回已发出的内容|确定|
|应在 1.0 前修|J/XdesxRuntime.java:163–171,266,280,375,428|重启交错时旧监控可请求停止新 Linux 会话，菜单还会沿用上一轮索引|桌面退出或错开应用|4303003d 串行后台启动，旧令牌不能再触发停止，每轮独立菜单。连续启停并改变应用列表，核实单一会话和菜单目标|确定|
|应在 1.0 前修|J/XdesxRuntime.java:428–431|面板客户端读超时或断连的异常传到会话关闭逻辑|整个桌面退出|e7cbb101 隔离单次请求 I/O 异常，限制为 9216 字符。真机复测超时后下一条通知可用|确定|
|应在 1.0 前修|T/display-check.sh:86，linux/hwvideo/phone-check.sh:43,95,283|按公共前缀清理会误杀并行检查，命令替换还丢失进程组记录|验收中断或残留|bf532c8d 只清理自身后台进程组。Lima 双实例模拟中断和忽略 TERM，真机检查后无测试 Chrome 残留|确定|
|应在 1.0 前修|R/ScreenShareSession.java:244–245,351,413|换 Surface 时 attach 持锁等旧输出线程，同一线程又在等锁|界面停顿 300 ms|03a184c4 用 volatile codec 判定退出，出队后复核归属。JVM 模拟 3 次从 300–307 ms 降至 15–16 ms|确定|
|应在 1.0 前修|R/AvcReceiver.java:83–92,136,292|前一处乱序的计时沿用到后一处，两个均在 12 ms 内的缺口被误判丢包|丢帧及额外关键帧请求|6a2f3853 只按仍在等待的最早分包计时。保留 12 ms、96 包上限，覆盖真丢包与连续乱序|确定|
|应在 1.0 前修|R/ScreenShareSession.java:495–502|输入缓冲区超时静默丢帧，容量不足时已取出的槽未归还|后续依赖帧可能花屏或冻结|b614e59b 归还不可用的槽，记录丢帧并按现有限频请求关键帧。模拟跳过依赖帧直到恢复|确定|
|应在 1.0 前修|R/AvcReceiver.java:236–265|H.264 片段不完整仍可发送部分画面，没有 SPS/PPS 也结束恢复|回退 H.264 后画面异常|9fa6dff3 检查整帧和参数集，覆盖分片丢头尾、截断聚合及分片间元数据|确定|
|应在 1.0 前修|R/ScreenShareSession.java:203–211,784，R/DirectSession.java:134–159|连接尚未完成就断开，旧握手或等待仍占用媒体端口|立即重连失败，Mac 虚拟屏可能延迟恢复|6880eafe 允许取消建连中的套接字和启动等待。回环测试覆盖唤醒、控制和等待，实机复测取消后立即重连|确定|
|应在 1.0 前修|R/AudioReceiver.java:34–35,217–225，R/MediaClock.java:93–100，R/ScreenShareSession.java:488,607|浏览器视频开声时，音频播放时钟让视频在入解码器前排队，拖动窗口明显滞后|交互延迟|c3b55aa0 左键按住并移动时缩短等待，暂停移动后渐进恢复。补充入解码器前的帧龄诊断。需新 APK 做下述对照|很可能|
|可以 1.0 后修|R/AvcReceiver.java:229，R/ScreenShareSession.java:498–501|HEVC 整帧转入解码器前额外复制一次|逐帧分配和复制|446509e5 同步传有效长度与复用数组，回放 180 帧逐帧像素一致|确定|
|可以 1.0 后修|R/AvcReceiver.java:56–74,300–302|HEVC 无帧报 AVC，DETACH 缺少队列和解码丢帧数|诊断误导|859cbe0b 区分编码及无包情况，补连接累计计数。只记录数值|确定|
|可以 1.0 后修|J/XdesxRuntime.java:173–205,263–268|每个应用都重新枚举图标目录|应用多时启动开销增加|36ae191e 每轮只枚举一次。模拟 200 个应用共 1001 个文件，保留 601、移除 400|确定|
|可以 1.0 后修|J/XdesxRuntime.java:147–156，J/ProcessTable.java:24|监控每秒遍历整个进程表|后台重复 I/O 和分配|2de95889 稳态复核两个 PID，身份或父子关系变化时重新发现。模拟 200 个进程的 stat 调用降至 2 次，未测真机功耗|确定|
|可以 1.0 后修|linux/vendor-wsi/window-system-integration.patch:226–240|AHB 渲染 fence 等待失败仍返回成功|丢失错误，提交端可能继续使用异常交换链|9e55bbdd 保留 X fence 唤醒，并向现有交换链错误路径传递结果。vendor 实测持续呈现及销毁重建，失败分支需受控注错|确定|

- 413aec65 增加独立 BDA 探针，分离地址功能、实际解引用及导入内存的影响。
- 0193326a 按负责人决定移除 T/host.sh:242 和 T/clipboard-check.sh:162 的跨端图片签字项，保留可选说明和 X 内已有 PNG 回归。C/clipboard.c:332–344 的 X 图片仍只供 X 使用。
- bb726245 记录复核证据、测试边界和接手步骤。
- c0388c24 记录负责人确认的 RC 节奏和分阶段验证计划。
- 3e4eb3a5 要求 BDA 日志包含目标绑定标记，修复旧版 Bash 直接运行失败。Mac 与 ARM64 Ubuntu 均已通过 `bash linux/vendor-wsi/desk-bda-selftest.sh` 的模拟测试。

- 4b211c5a 将 INCR 首次通知超时与属性复用回归纳入 clipboard-check.sh，复用 2 MiB 文本。
- 9ce4a4d0 同步模拟验证与第二版探针包。
- 5398756a 根据 Adreno 830 实测修正原生内存类型。
- 9d442901 记录手机结果与第三版探针包。
- 19634193 要求 mpv 正常结束，硬解后回退软件解码判失败。
- d3837328 修复 xprobe.py 启动失败时把探针错误判成三个缩放错误的问题。
- 2b1f2e43 区分 Chrome WebCodecs 配置支持和实际 H.264 播放。四项都需有明确肯定回答，高通路径核实 AHB 查找，并按掉帧率 ≤ 1% 计算。

## 已验证的范围

- rc.7 Actions 49009280393 的 APK 对 SHA256SUMS 通过。包内 GPU bundle 摘要为 `14fef3f40c90c0de82a45b3df84830954d6cf503653587a338a14cd6fb6b233c`，Burrow 为 `1f259fce2d2baaa992afc311e616c2115172117781d5614644afa17c7fd32bfd`，与记录一致。xdesk23 实物 SHA256 为 `72d7a3d356f3c362de68e0c98fd2c75bcb52467ef51f6d25338533c5656bc890`。对照二进制字符串、环境导出和 Burrow 可见目录，核了 HYBRIS_LINKER_DIR、XDESK_KOPPER、XDESK_AHB_WSI、XDESK_WINE_PLACED。字符串只能证明名称存在，路径命中仍需实机验证。
- xdesx-apt 的 InRelease 用内置公钥验签通过，Packages 摘要匹配，有 39 和 40。下载的 core 40 校验通过，xdesk-gpu 与基线相同。`sh linux/check/check-need.sh --self-test` 和 `sh linux/check/check-need.sh --published` 均通过。NEED=40。实际锁为 runtime-debs-2026-12-11-22d16d52，61 项哈希与本次 Termux main/x11 aarch64 索引一致，无需追版。Steam 安装脚本检查了固定摘要，未实际安装。
- 静态复核 J/BuiltinLinux.java:176 的 INTERACT_ACROSS_USERS_FULL 广播权限、J/XdesxRuntime.java:447 整行白名单、面板 SSH 和重启动作、A/xdesk-sshd:17,37–41 默认回环及公钥认证、docs/security.md:19,81 浏览器沙箱说明。未在这些点确认新的阻断项。没有实测 shell 注入服务、系统 seccomp、外屏恢复、无 Wi-Fi 或长时存活。
- 本地 JDK 21 编译 standalone release Java，跳过 packageXdesxRuntime。NDK 29 借用相邻工作树的编译参数和依赖头，针对本分支 clipboard.c、activity.cpp、cmdentrypoint.cpp 编译对象通过。Lima ARM64 上应用 WSI 补丁并用锁定 Vulkan 头编译链接通过。没有构建或安装新签名 APK。
- 改动的 shell 脚本做过 bash -n。Lima 模拟 locale 失败、假成功、并发只生成一次及回退继承。模拟 GPU helper 缺失、失败、成功、已完成离线分别退出 5/5/0/0。模拟 dpkg 残留和未配置。假 adb/SSH 下 XDESK_SERIAL=wrong 加 --serial mock 只选 mock，设置失败、相同、不同分别 MANUAL/PASS/FAIL，私有哨兵不回显，无 logcat 证据为 NOTE。

## rc.7 实机基线，2026-12-12

小米 15 Ultra，Adreno 830，负责人确认游戏加速，测试期间 xdesx 前台。Ubuntu 26.04.1 arm64，core 40，xdesk-gpu 与仓库摘要一致，xdesk23 三项驱动文件状态匹配，kgsl 和 termuxva 指向同一 libgallium。只有一个 Freedreno ICD。GPU 包与上文 rc.7 摘要相符。已编译 clipboard-incr.c，未改动用户剪贴板。

|会话|实测|判读|
|---|---|---|
|Turnip，SSH 显式 xdesx-gpu-run turnip|driverID 18，Vulkan 1.4.363，193 项扩展，扩展检查 30 PASS，三组 type 0 全部 VERIFIED|SSH 无 X，surfaceless EGL 给出 4.3，不能据此签桌面 zink 版本|
|原厂，Xfce 终端|driverID 8，Vulkan 1.3.284，170 项扩展，扩展检查 29 PASS。首次 placed 6 组通过，direct 6 组 NOTAPPLIED|原生缓冲区允许 0x41，导入缓冲区允许 0x12，不能对两者都要求类型 1/4|
|原厂，更正对照后|连续两轮各 12/12 ALIVE。24 份日志均 VERIFIED 128 × 1 MiB，12 份 placed 日志均有正确类型的目标导入记录|本负载未复现设备丢失和数据错误，不能排除真实 DXVK 的地址生命周期、低地址映射、双设备或具体着色器问题。其他型号不支持这些类型时保留 NOTAPPLIED|

负责人切到原厂并重启 Ubuntu 后，原 SSH 服务仍是 Turnip 环境，未暴露 /vendor。J/BuiltinLinux.java:1625,1654 明确保留 SSH。勿凭桌面选择推断 SSH 会话。以桌面新终端为准，核实 VK_DRIVER_FILES、driverID 与 bundle。测试后恢复原 ~/.bashrc 并逐字比较，手机回到 ChatGPT，保留原厂驱动。未运行 host、完整 all、Steam 或游戏。

原始日志在手机 `~/cbt/rc7-audit-9ce4a4d0/`，Turnip 为 bda-results.s6SDwi，原厂首轮为 bda-results.evUDTM，复测为 v3/bda-results.QHq9I5 和 v3/bda-results.Z0K0wV。本机归档 `build/audit/rc7-adreno830-results.tar.gz`。这些是 rc.7 已安装包的结果，尚未验证本分支的 APK 改动。

## rc.7 高通桌面复测

**Chrome 视频仍未达标。** 负责人确认游戏加速，Xfce 终端运行，隔离 HOME、缓存和浏览器配置。未安装包。测试素材为 H.264 1920×1080，60 fps，10 秒循环。记录为累计掉帧数 / 总帧数，启动阶段全部计入。

|轮次|约 5 秒|约 10 秒|约 15 秒|完整样本掉帧率|
|---|---|---|---|---|
|首次|16/286|16/587|17/884|1.92%|
|复测 1|12/299|12/599|13/898|1.45%|
|复测 2|10/299|10/599|23/898|2.56%|
|复测 3|13/301|13/600|13/898|1.45%|

- 共享内存 3 PASS，XShm 24000 像素无差异。首次漏传 xprobe.py，面板缩放误报三项。补齐后 display 18 PASS、0 FAIL，125% 对应 Xft/DPI 120 pt、窗口因子 1。未跑 VLC 和外屏。mpv VA-API、Firefox EGL/VA 探针和同进程、跨进程帧导入均通过。
- Chrome 159 四种配置均返回 true。实际只播放 H.264。四次均看到 31 个 AHB 表面及 64 条 lookup hit。不能据此签字通过所有编码的端到端硬解。Chrome 结果修订在本轮手机脚本部署之后，已本地重放判定逻辑，下一轮仍需用最新版完整跑。
- 手机目录为 ~/cbt/rc7-audit-9ce4a4d0/desktop1、desktop2。临时终端钩子自动恢复，原始 ~/.bashrc 已逐字核对。不要用临时包装脚本的 finished 状态替代每个子测试的退出码。

### Chrome 启动与循环播放对照

在同一高通桌面按长、短、短、长顺序，用隔离配置分别启动 Chrome。短片是原 10 秒视频，长片用 ffmpeg -stream_loop 2 -c copy 无重编码拼接为 30 秒，播放观察期内没有浏览器 seek。每 0.5 秒记累计帧，每次由 timeout 在 20 秒主动结束（124 是计划结束）。下表保留约 15 秒的原始观察点，未扣除启动帧。

|组别|第 1 秒累计掉帧|第 15 秒掉帧 / 总帧|是否有 seeking|
|---|---:|---|---|
|长 1|24|25/898|无|
|短 1|10|12/897|有|
|短 2|14|16/897|有|
|长 2|11|11/900|无|

59/64 个丢帧出现在首秒，长片也超标。短片两次回跳各多掉 2 帧。证据只定位到时间段，不能确定根因。下节在相同素材上比较保持硬解与关闭硬解、启动时是否创建 WebGL 上下文，记录首个解码帧、首次纹理导入和 requestVideoFrameCallback 的时间。只在临时探针做对照，保持正式验收阈值与启动帧统计。仍需 Turnip 同条件复测。

本机归档 `build/audit/rc7-video-results.tar.gz` 包含桌面脚本结果、四组采样及页面。手机目录 `~/cbt/rc7-audit-9ce4a4d0/ab`。Chrome 新判定对四份日志的筛选字段重放均只报掉帧超标，另测过 9 个模拟样例。mpv 两套判定分别测过正常、超时、信号、非零退出、软件回退和无关回退提示。xprobe 验证了无法启动、有正确输出、无 owner 三种情况。此次只修改检查脚本，未修复 Chrome 掉帧。

### 高通首帧对照与本轮回归

rc.7 APK，Adreno 830，Chrome 159，同一 1080p60 H.264 视频。临时配置正序、逆序各一次。约 5 秒时统计掉帧数/总帧数。

|条件|第一轮|第二轮|首个回调的 processingDuration（毫秒）|
|---|---|---|---|
|正常硬解|6/298|9/299|86.5、63.5|
|页面不创建 WebGL|17/298|18/298|88.1、79.7|
|强制软件解码，仅诊断|1/303|1/302|14.6、15.8|
|推迟 play 1.5 秒|6/215|14/213|61.8、62.3|

延迟组已加载视频源，回调可能在 play 之前发生。两次软件解码均无 AHB 命中。未证明特定组件是根因。新版 phone-check.sh 在原 APK 上 5 PASS、1 FAIL，Chrome 掉 14/898 帧（1.56%），保留 1% 标准。

另用新建和复用的同一配置各测一次。相对 BEGIN_PLAY，首次 AHB 注册日志到达为 +24/+25 ms，首次查找命中 +91/+98 ms，页面报告首次回调 +102.8/+110.5 ms，约一秒掉 12/8 帧。日志到达时间不能直接当作 GPU 耗时。下一步用同一时钟记录 MediaCodec 配置、启动、首个输入输出和前几次 AHB 导入，并在 Turnip 复测。未更改默认解码路径。

本机归档 `build/audit/rc7-startup-results.tar.gz`，SHA256 `f44b05e36f84785f0f6aee906b70d53ff9e0ff511e967414296384af9a9d79d1`。本轮 Android 修复通过 standalone release Java 编译（跳过 runtime 打包），生命周期 415+29 项通过。另抽取实际代码做 JVM 测试，覆盖过期关闭、消息边界和进程被替换等情况。手机仍为 rc.7，以上 Java 改动需在新 APK 上复验。

## macOS 自带高性能屏幕共享，2026-12-12

仅评估共享桌面。负责人在本机和手机 rc.7 手动连接拖窗。未录屏，Sill 不在这条链路内。以下基线来自 XdesxScreenShare 标签，未安装新 APK。

- 22:01:18.836 开始。第一次登录后收到了类型 20 而非预期的初始画面更新，22:01:23.926 开始重试。第二次 22:01:34.935 完成登录，22:01:35.172 收到初始矩形，22:01:40.175 完成媒体配置。连接共 21.339 秒，首帧 23.191 秒。此前另一轮曾无画面回退 H.264，不能据此认定 HEVC 硬件失败。
- 2828×1200，c2.qti.hevc.decoder，协商配置中标示 60 Mbit/s。首个视频 RTP 到回调约 47 ms，首个完整关键帧到回调约 33 ms，包含排队等时间。22:02:21.972 摘下画面时视频 37329 包均认证通过，收到 50409297 字节，1955 个组装帧。按首包至摘下约 40 秒折算 10.1 Mbit/s、48.9 组装帧/秒。不能当作拖窗瞬时帧率或实际呈现帧率。
- 22:01:49.152 报序号缺口 451，随即要求关键帧。缺口来源未知，不能直接归为网络丢包，也不能归因于已修复的连续乱序。下一版本比对 DETACH 中 gaps、reordered、queue_drops、decoder_drops。先看首次握手类型 20 的稳定复现和阶段耗时，保留未知消息的拒绝处理。未缩短用于等候 Mac 媒体端点的 5 秒延时，未改协商档位或解码器运行频率。
- 7 组 `sh lorie-app/src/test/screenshare/run.sh` 和 release Java 编译通过。独立合成测试用 VideoToolbox 编码 2560×1440 HEVC Main 60 fps，目标 25 Mbit/s，180 帧拆为 8025 包。在 JVM 里经测试 SRTP、序号回绕、每帧两次乱序和生产组帧代码，最后由 FFmpeg 解码。刻意每帧重复同一故障，b614e59b 报 180 个假缺口，6a2f3853 后 360 次重排、零缺口、180 帧逐帧像素校验匹配。测试不覆盖实际网络和 Android MediaCodec。下一 APK 复测冷连、连接中取消重连、窗口改尺寸、拖动及静止后恢复，分别记录 LAN 与远程链路。
- 本机证据 `build/audit/rc7-mac-native.tar.gz`，SHA256 `e3919206ddc9548f9e666c70692f942e1dae9f60011333d7e6e1c93c8b57eb5c`。含合成码流、回放程序、测试输出、过滤后的共享日志。临时脚本依赖审计工作目录的路径变量。

### 浏览器播放有声视频时拖窗，2026-12-12

负责人在同一次原生共享会话对比暂停、静音播放、开声播放，仅开声时明显拖后。rc.7 的 XdesxShareAudio 日志 22:09:50、22:10:00、22:10:10 采样中，已写入帧数减播放头分别为 9504、9504、9600，按 48 kHz 折算约 198、198、200 ms。三次均无音频欠载。它们是音频排队量，不能直接当作拖窗延迟。期间也有一次 2 包缺口。原 videoWaitMs 只反映当前一帧计划再等多久，视频包可能早已排在接收队列里，静音后旧值还可能残留。不能凭此排除音频时钟的影响。

c3b55aa0 保持音频缓冲和视频压缩配置不变。拖动时不再等待音频，已等待的帧每 10 ms 复核一次，不主动丢参考帧。最后一次移动后留 200 ms，再按收到的每 5 ms 视频增加 1 ms 同步等待预算。若音频提前 200 ms，约 1.2 秒恢复。代价是拖动和恢复期间画面可能暂时领先声音。普通点击和无按键移动不触发。新增 rtpToSubmitMs 从首包的本机接收时间算到送入解码器，包含队列和解码输入等待，不含实际解码、显示和 Mac 发包前的耗时。

8 组共享检查、release Java 编译通过。抽取实际 frame 方法，模拟解码器和 60 fps、200 ms 提前量，移动中采样约 1 ms，停止后逐步恢复。测试不代表真机端到端延迟。本机归档 `build/audit/rc7-mac-drag.tar.gz`，SHA256 `05fe8cc3bd271d654ff1de088cec0aa45906b609ac01324ef4326cdb95c12fdb`。新 APK 复验同一视频三种状态，每段拖动至少 20 秒。比对 XdesxShareAudio 的 rtpToSubmitMs、videoWaitMs、underruns 与 DETACH 的 decoder_drops、queue_drops；重点观察开始拖动时是否因追帧触发关键帧请求，停止后是否恢复音画同步。

## rc.8 真机验收计划与命令（原交接）

由 Claude 集成并以 publish=false 构建，负责人确认后再做全新安装、安装测试包和切驱动。先验无缓存解包、更新 core、Mesa 校验、桌面、中文 locale，再验中断下载重试和已完成后断网启动。确认 SSH 公钥登录与 LAN 开关、面板切驱动重启后仅有一套会话。切换前保存工作，host 会停启应用。不要把 --install 用于留有数据的设备。

两种驱动分别执行以下步骤。Mac 端在集成仓库运行，设备端保留 linux/check、linux/hwvideo 相对结构，脚本可执行。先保存各轮报告，避免相同 beta 的后一轮覆盖前一轮。保持游戏加速和前台，实测硬解与掉帧。all.sh 会安装测试依赖，须先获授权。

```bash
# Mac
XDESK_NO_SCREEN_OFF=1 XDESK_SERIAL=100.87.29.44:5555 \
XDESK_SSH_KEY=~/.ssh/xdesx_guest_claude XDESK_SSH_USER=xdesk \
bash linux/check/host.sh --beta 1.0.0-rc.8
# Xfce 终端，在 ~/cbt/rc8 下
bash linux/check/all.sh --beta 1.0.0-rc.8
```

- 在记录纯净环境后按授权安装 Firefox、Chrome 和测试工具。Steam、游戏及其依赖不在 1.0 范围内。
- Xfce 终端跑 `bash linux/check/clipboard-check.sh`。两个 X 客户端同时粘贴、其中一个中途关闭、手机连续复制两次并切回 X 复制，切屏后再粘贴。应无串贴或挂起。复制整个 linux/check 目录，含 clipboard-incr.c。脚本自动编译并延迟 11 秒确认首次 INCR 通知，验证超时、同属性改请求 TARGETS 及新粘贴恢复。该测试已在 ARM64 Xvfb 上用模拟选择所有者验证，正常退出 0，故意注入复用后旧分块、超时后旧分块和完全静默时均退出 1。真实 lorie 仍待测。检查 logcat 与验收日志无测试文本。
- **大文本验收边界**。2 MiB X → X 逐字节测试不能代替跨端。手机端若能放入 2 MiB ASCII，桌面用 `xclip -sel c -o | wc -c` 预期 2097152，再比较摘要。反向 V/LorieView.java:840–848 的纯文本经 Binder 拒绝时仅保留 X 副本，手机可能仍是旧内容。需实测短文本双向及超大文本降级、不崩溃。若仍要求两向均超过 1 MB 必达，当前不能签字，应先确定接收端支持的传输方式，URI 也不保证任意应用能按文本粘贴。
- 人工记录横竖屏、热插拔、全屏及恢复、断网切网、强杀恢复、停止无残留、Mac 局域网发现拖窗、输入法长文本、麦克风和摄像头。熄屏 30 分钟由负责人另行安排，自动脚本禁熄屏。后台一小时长测及其余 MANUAL 按实际结果签字。

## 1.0 后独立阶段，DXVK 3.x 调查存档

r142 的 CAPTURE_REPLAY 失败只涉及抓帧。暂不隐藏 BDA，不按应用改配置。先跑无需 Steam、游戏、显示或安装包的实验。已在 ARM64 Lima llvmpipe 跑通三组 control，高通实测见下。预编译包在本工作区 build/audit/bda-arm64-v3.tar.gz，未入 Git，SHA256 为 `626256d0a037ffacc4baf7e3b951757020d5d9db2179f50a63fbc73d906f8ad0`。若被清理，可在 ARM64 Ubuntu 有 gcc、libc6-dev、libvulkan-dev、glslang-tools 的环境运行 `bash linux/vendor-wsi/desk-bda.sh build`，将同目录的 desk-bda.sh 和 bda-probe 一起复制。

```bash
# Mac，已有 18223 转发时，在 audit-rc7 根目录运行
ssh -i ~/.ssh/xdesx_guest_claude -p 18223 xdesk@127.0.0.1 'mkdir -p ~/cbt/rc7-bda'
scp -i ~/.ssh/xdesx_guest_claude -P 18223 build/audit/bda-arm64-v3.tar.gz xdesk@127.0.0.1:cbt/rc7-bda/
ssh -i ~/.ssh/xdesx_guest_claude -p 18223 xdesk@127.0.0.1 'cd ~/cbt/rc7-bda && tar xzf bda-arm64-v3.tar.gz && chmod +x desk-bda.sh bda-probe'
# 当前 Turnip 和负责人切换 vendor 后各在新桌面终端执行一次
cd ~/cbt/rc7-bda && bash desk-bda.sh
```

每次生成 bda-results.*/summary 和各组日志。Turnip 对照看日志 driverID。vendor 核实 Qualcomm 驱动，比较 direct 0/6、placed 1/4 各自的 ssbo/flag/address，共 12 组。每组 128 轮 1 MiB，GPU 写入后 CPU 逐字校验。placed 成功另要求目标分配前有 android-blob 路径证据。此实验没有低 4 GB CPU 别名、双设备或真实 DXVK 着色器。

- 仅 placed 的 flag/address 失败，优先检查导入分配标志和地址能力。仅 address 失败，优先检查着色器实际地址访问。仅某一类型失败则保留另一类型作对照。ssbo 也失败要先查导入和同步。direct 同样失败不能归因于 AHB。
- LOST 表示观察到设备丢失，MISMATCH 表示读回错误。CRASH、TIMEOUT、ERROR 分别取进程、等待和 API 错误日志。NOTAPPLIED 表示前提或路径未证实，不算通过。ALIVE 只覆盖本组。全部通过仍需真实负载。
- 下一步在独立 stream/dxvk3 环境按 gfxr/build.sh 重建 r142 抓帧层和部署目录，恢复游戏及脚本前提后运行 `bash desk-r142.sh cap311`。核实禁用地址捕获重放的补丁生效、确实产生丢失前帧，再重放定位 draw/dispatch。旧 ~/cbt 已清空，不可直接假定可跑。不要合并该调查分支。WSI 错误传播修复不证明游戏问题解决。

## 发布决定

未改 xdesk-core、NEED 或 Mesa。按 Mesa xdesk23 → xdesx-apt core 40 → APK，前两项已有匹配产物，无需发 41。WSI 随 APK 重建，需复核新 bundle 摘要和驱动加载。release.yml 的 publish=true 检查 main 和已发布 NEED，linux-apt.yml 自动分支条件不能代替发布核对。xdesx-apt 的 publish.yml 从 n2ray/xdesx checkout 输入 ref，未来发布传完整 SHA，工作流本身也接受分支。签名沿用 XDESK_KEYSTORE_B64、XDESK_KEYSTORE_PASSWORD、XDESK_KEY_ALIAS、XDESK_APT_KEY。rc.7 为 11000007，正式版 11000999。

### 下一轮 RC

1. **浏览器与视频**。定位高通 Chrome 首秒丢帧，分离解码、AHB 导入和呈现。保留整段 ≤1% 标准，分别报告首秒、稳定段和循环切换。Chrome、Firefox、mpv 按编码核对实际播放、硬解路径和音画同步。
2. **桌面稳定性**。复验空间不足预检、初次麦克风选择与已保存偏好。覆盖窗口切换、外屏热插拔、输入与大文本、Mac 有声共享、断网重连、后台一小时及负责人安排的熄屏 30 分钟。
3. **放行**。最终候选版全新安装，双驱动运行新版 all.sh 和 host.sh，自动检查零失败，人工项由负责人确认。发布前再核对文案、main 和发布顺序。
