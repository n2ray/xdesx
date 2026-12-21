# 1.2.0-beta.3 原生移植审计

对照 [1.1.2 功能审计](review/audit112/audit.csv)、[双屏定稿](index.html)、[设计规范](design/index.html) 与 [beta.3 代码](https://github.com/n2ray/xdesx/tree/3992c542053737f32540405c8508220d2164206d)。后续确认优先于演示页面。范围包括手机、外屏、窗口管理器、Android 服务和桌面间的交互。

「补齐」记录本轮修改，「保留」说明原能力继续可用的代码路径，「实机」表示结论依赖特定设备或服务。这是移植对照表。最后一列是复测方法，不能计为已通过的测试。

## 仍有差异

- 启动器用滚动网格或列表。没有原型的分页点。窗口按钮依应用能力显示。启动器只按可靠标识匹配已运行窗口，Linux 任意窗口的切换和关闭仍由顶栏处理。
- 手机和桌面分别管理本端交互。原型的演示场景、主题商店、假日程和模拟设备不随 APK 分发。日期面板打开日历应用，不把选中日期当作已同步日程。
- 使用 Android 标准主屏组件。缺少预览图时回退为应用图标。支持最多 12 个，每轴 1–6 格，遵守提供方的尺寸约束。尚未实现组件内滚动、跨用户或厂商私有卡片。首次系统绑定和配置仍需要手机。
- 视觉以原生控件为准。系统授权、接收端、车载和第三方应用内部页面保留平台交互。未执行所有设备与语言组合的逐像素比对。

## 证据范围

- [GTK 桌面回归](../../tools/xdesx/test-desktop.c) 在普通与分层窗口管理器下测试桌面右键、组件分组与网格、音量命令、日期、电池、十个设置页、通知和壁纸。使用受控的 Android 状态和设备资料。
- [面板事件](../../tools/xdesx/test-panel-events.c) 覆盖 Mac 连接参数、三语、重复启动、异步通知与失焦等路径。[下拉测试](../../tools/xdesx/test-settings-scroll.c) 检查滚动行为和主题加载。它不能证明所有真机无闪烁。
- Android 运行时及 Java 编译、主题检查、按键、生命周期、音频、屏幕共享、输入桥接和启动脚本通过。Android 15 独立组件测试验证授权、请求预览、点击、改尺寸、密集推送和释放。未在用户的生产环境执行重置、删除或授权变更。

## 条目

| 编号 | 事项 | 本轮 | 原生实现 | 复测重点 |
| --- | --- | --- | --- | --- |
| X01 | 无外屏时怎样进入或退出手机桌面 | 保留 | 按外屏和车载状态提供进入或退出手机桌面。手机更多不再跨屏打开全局设置或切换窗口。 [XdesxPhoneControls.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPhoneControls.java) · [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) | 无外屏启动，接入后拔线，确认桌面回内屏。 |
| X02 | 连接权限与输入服务恢复 | 保留 | 连接权限仍进手机授权和输入服务恢复流程。 [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) · [ActivationPage.java](../../lorie-app/src/main/java/com/termux/x11/ActivationPage.java) | 分别拒绝、重试、恢复已配对服务，确认返回位置。 |
| X03 | 车载桌面有独立约束 | 实机 | 保留车载独立入口与音频约束。 [XdesxCarActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxCarActivity.java) · [XdesxPhoneControls.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPhoneControls.java) | 停车状态、单指路径和车机路由待车载设备验证。 |
| X04 | 浏览器访问范围与控制授权 | 保留 | 浏览器访问及控制分开，沿用已授权客户端策略。 [XdesxPhoneControls.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPhoneControls.java) · [WirelessDisplay.java](../../lorie-app/src/main/java/com/termux/x11/WirelessDisplay.java) | 用两个浏览器确认可查看与可控制边界。 |
| X05 | 服务开关、访问地址与断开动作 | 保留 | 关闭服务与断开当前连接分开，保留地址列表。 [XdesxCast.java](../../lorie-app/src/main/java/com/termux/x11/XdesxCast.java) · [XdesxPhoneControls.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPhoneControls.java) | 断开后测试地址，再关服务确认不可用。 |
| X06 | 附近接收器与已配对重连 | 保留 | 保留附近设备、手填主机、端口、配对与重连。 [XdesxPhoneControls.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPhoneControls.java) · [XdesxCast.java](../../lorie-app/src/main/java/com/termux/x11/XdesxCast.java) | 接收端首次配对、离线重试及已配对重连。 |
| X07 | 外屏旋转缺少独立确认与回退 | 补齐 | 显示卡片使用 Android 的输出名称、尺寸和刷新率，另列桌面实际渲染尺寸。沿用外屏旋转确认。 [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) · [XdesxPanelState.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPanelState.java) | 旋转后不确认，检查回退，随后切换显示器。 |
| X08 | 每块屏幕的配置与全局窗口记忆 | 保留 | 显示按屏幕保存参数，窗口记忆单独设置。桌面与窗口页先展示布局动作。 [XdesxPanelState.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPanelState.java) · [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) | 在两块屏幕设置不同缩放，断开再连。 |
| X09 | 缩放档位与并发上限默认值 | 保留 | 沿用手机及外屏各自的默认值，保留原生渲染、过滤、帧率和并发上限选项。 [XdesxPanelState.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPanelState.java) · [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) | 旧偏好和全新安装分别核对。 |
| X10 | 合成降级、窗口管理器停止与手机救援 | 保留 | 关于页及手机救援保留合成回退、恢复原生显示与窗口管理器恢复。 [panel-wm.h](../../lorie-app/src/main/assets/xdesx/panel-wm.h) · [XdesxPhoneControls.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPhoneControls.java) | 测试机故障注入已覆盖重启，真机还需测黑屏救援。 |
| X11 | 原生全屏的退出与输入释放 | 保留 | 手机全屏栏保留退出、游戏直通和释放输入。 [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) · [XdesxFullscreenBar.java](../../lorie-app/src/main/java/com/termux/x11/XdesxFullscreenBar.java) | 全屏游戏失焦、切屏和输入法弹出后检查焦点。 |
| X12 | 标题栏四按钮需要能力判断 | 保留 | 标题栏按能力提供全屏、最小化、最大化和关闭，保留应用自绘标题栏。 [frame.h](../../tools/xdesx/wm/frame.h) · [panel-tasks.h](../../lorie-app/src/main/assets/xdesx/panel-tasks.h) | 无全屏能力的窗口不显示无效入口。 |
| X13 | 运行任务右键与分组批量操作 | 补齐 | 顶栏保留分组、按窗口操作、全部关闭和显示桌面。空白处右键新增五个桌面动作。 [actions.h](../../tools/xdesx/wm/actions.h) · [panel-tasks.h](../../lorie-app/src/main/assets/xdesx/panel-tasks.h) | 确认应用内部右键菜单与 Alt 拖动不被抢占。 |
| X14 | 启动占位、分身及窗口身份 | 补齐 | 沿用启动占位，启动器右键按完整 Android 用户和类名列出已有窗口。 [panel-tasks.h](../../lorie-app/src/main/assets/xdesx/panel-tasks.h) · [AppCatalog.java](../../lorie-app/src/main/java/com/termux/x11/AppCatalog.java) | 同名应用、分身和不同用户分别核对归属。 |
| X15 | Linux 应用独立缩放及重启确认 | 保留 | Linux 启动项保留独立缩放及兼容性入口，补 Ubuntu 设置直达。 [panel-launcher.h](../../lorie-app/src/main/assets/xdesx/panel-launcher.h) · [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) | 重启确认取消应保留正在运行的应用。 |
| X16 | 启动器真实目录与快捷键 | 补齐 | 网格和列表改为两个按钮，保留筛选、搜索、收藏、机型和组件入口。Ctrl 或 Meta 加 F 仅在启动器内生效。 [panel-launcher.h](../../lorie-app/src/main/assets/xdesx/panel-launcher.h) · [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) | 目录更新、切视图后检查焦点及滚动。仍用连续滚动。 |
| X17 | 旧 Fn 方案可能整组无法加载 | 保留 | 复用原方案存档和双区域编辑器。更多菜单显示当前方案。 [PhoneFunctionKeys.java](../../lorie-app/src/main/java/com/termux/x11/PhoneFunctionKeys.java) · [KeyProfiles.java](../../lorie-app/src/main/java/com/termux/x11/KeyProfiles.java) | 载入旧方案后重排、改名、删除，重启复查。 |
| X18 | 快捷键语义、粘滞和长按 | 保留 | 按键语义和长按处理沿用原键盘路径。 [PhoneFunctionKeys.java](../../lorie-app/src/main/java/com/termux/x11/PhoneFunctionKeys.java) | 长按、粘滞和切换方案后确认修饰键释放。 |
| X19 | 输入法选择不能写死两种语言 | 补齐 | 顶栏与输入设置共用真实输入法列表及系统选择器。 [panel.c](../../lorie-app/src/main/assets/xdesx/panel.c) · [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) | 切换第三方输入法后回到 Linux 文本框。 |
| X20 | 开孔、键鼠直通与按钮溢出 | 保留 | 横竖屏工具条保留开孔避让、Fn、直通和全屏动作。 [PhoneControlBar.java](../../lorie-app/src/main/java/com/termux/x11/PhoneControlBar.java) · [XdesxPhoneControls.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPhoneControls.java) | 中孔、偏孔和最大按钮数需在对应设备复测。 |
| X21 | 浮动 Fn 与输入法避让 | 保留 | 竖屏 Fn 位于触摸板上方，横屏保留半透明浮条、抓手及横滑。 [PhoneFunctionKeys.java](../../lorie-app/src/main/java/com/termux/x11/PhoneFunctionKeys.java) | 两种方向弹出键盘后，检查拖动与按键滑动互不抢占。 |
| X22 | 触摸板完整手势仍需保留 | 保留 | 触摸板沿用原手势，移除左右实体按钮的占位。 [Touchpad.java](../../input-core/src/main/java/io/github/n2ray/xdesx/input/Touchpad.java) | 单击、双指右键、滚动、拖动及取消。 |
| X23 | 设备保存及旧凭据失效 | 补齐 | Mac 设备改为逐行列出，连接、全屏、设置和移除直接可见。移除仍确认。 [panel-mac.h](../../lorie-app/src/main/assets/xdesx/panel-mac.h) · [XdesxMacProfiles.java](../../lorie-app/src/main/java/com/termux/x11/XdesxMacProfiles.java) | 改账户后验证旧凭据失效，取消移除时记录不变。 |
| X24 | 七字段存档与隐藏的性能选项 | 保留 | 沿用七字段兼容记录，新设备固定 1080p 默认关闭，正式包不暴露性能记录。 [panel-mac.h](../../lorie-app/src/main/assets/xdesx/panel-mac.h) · [XdesxMacProfiles.java](../../lorie-app/src/main/java/com/termux/x11/XdesxMacProfiles.java) | 旧设备显式 1080p 保留，测试登录后的实际尺寸。 |
| X25 | 登录窗口、密码输入与焦点归属 | 实机 | 保留独立 Mac 登录窗口与手机输入法桥接。 [DesktopMacLogin.java](../../lorie-app/src/main/java/com/termux/x11/DesktopMacLogin.java) | 真实 Mac 验证密码遮挡、焦点和失败重试。 |
| X26 | 设备管理器直接全屏启动 | 补齐 | 保留管理器全屏入口和右键动作，单台设备可直接全屏。下方保留高性能共享限制和开启步骤。 [panel-mac.h](../../lorie-app/src/main/assets/xdesx/panel-mac.h) · [panel-launcher.h](../../lorie-app/src/main/assets/xdesx/panel-launcher.h) | 三语测试验证命令和重复点击抑制，远端画面待实测。 |
| X27 | 重置前置检查与数据丢失提示 | 保留 | Ubuntu 系统管理保留重置与移除的独立警告和状态检查。 [XdesxLinux.java](../../lorie-app/src/main/java/com/termux/x11/XdesxLinux.java) · [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) | 仅在可丢弃安装上测试取消、重置和移除。 |
| X28 | 安装、缓存、取消与目录刷新 | 保留 | 状态卡和五标签保留安装、取消、继续、缓存、重启和应用刷新。 [XdesxLinux.java](../../lorie-app/src/main/java/com/termux/x11/XdesxLinux.java) · [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) | 安装中断、离线和重新下载后核对状态。 |
| X29 | 当前驱动、下次启动与区域设置 | 保留 | 图形驱动独立于语言与时区，保留现用与下次启用的状态。 [XdesxLinux.java](../../lorie-app/src/main/java/com/termux/x11/XdesxLinux.java) · [panel-linux.h](../../lorie-app/src/main/assets/xdesx/panel-linux.h) | 在真实 GPU 上切换并重启验证。 |
| X30 | 手机存储、共享目录与按需授权 | 保留 | 文件与存储保留共享目录、手机公共存储说明和按需授权。 [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) · [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) | 授权拒绝、重新授权与重启后的挂载。 |
| X31 | 删除最后一把公钥不能推断 SSH 已停 | 保留 | SSH 服务状态和公钥列表独立显示。 [BuiltinLinux.java](../../lorie-app/src/main/java/com/termux/x11/BuiltinLinux.java) · [XdesxLinux.java](../../lorie-app/src/main/java/com/termux/x11/XdesxLinux.java) | 移除最后一把测试公钥后，以服务实际状态为准。 |
| X32 | 公钥长文本与单条提交 | 保留 | SSH 公钥使用多行输入和粘贴，沿用单条提交。 [panel-linux.h](../../lorie-app/src/main/assets/xdesx/panel-linux.h) | 长文本、换行和非法输入不应被静默截断。 |
| X33 | 可见即读、按组已读与清除快照 | 保留 | 通知继续分组、展开、已读、单项与批量清除确认。 [panel-notifications.h](../../lorie-app/src/main/assets/xdesx/panel-notifications.h) · [XdesxNotifications.java](../../lorie-app/src/main/java/com/termux/x11/XdesxNotifications.java) | 确认框打开后收到新通知，核对清除范围。 |
| X34 | 通知隐私与桌面免打扰的范围 | 保留 | 桌面免打扰、显示内容、授权和重连相互独立。 [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) · [XdesxNotifications.java](../../lorie-app/src/main/java/com/termux/x11/XdesxNotifications.java) | 切换免打扰后手机提醒不变，撤权后桌面不残留内容。 |
| X35 | 输出设备、系统音量与路由限制 | 补齐 | 控制中心改为整块开关。顶栏音量增加百分比、归零与恢复、首选输出列表，设备由 Android 枚举。 [panel-status.h](../../lorie-app/src/main/assets/xdesx/panel-status.h) · [panel-controls.h](../../lorie-app/src/main/assets/xdesx/panel-controls.h) | 测试固定音量和路由热插拔。归零只改媒体音量。 |
| X36 | 网络状态继承 Android 的边界 | 保留 | 网络沿用 Android 状态与详情，无桌面网络配置页。 [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) · [XdesxPanelState.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPanelState.java) | 断网、移动网络和 Wi-Fi 间切换。 |
| X37 | 更新失败阶段和安装器回调 | 保留 | 手机更多保留检查更新、下载和安装流程。桌面关于页说明入口位置。 [AppUpdate.java](../../lorie-app/src/main/java/com/termux/x11/AppUpdate.java) · [XdesxPhoneControls.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPhoneControls.java) | 未查询不提示新版本，检查取消、失败和安装器回调。 |
| X38 | 未找到对应写入指令的设置 | 补齐 | 电池面板读取真实电量和充电状态，可控制百分比并直达性能页。日期面板可翻月、回今天和打开日历。 [panel-status.h](../../lorie-app/src/main/assets/xdesx/panel-status.h) · [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) | 不展示模拟日程，不读日历，不加系统亮度开关。 |
| X39 | 字体下载、版本与开源致谢 | 保留 | 外观页保留字体下载和删除。关于页保留真实版本、致谢与诊断。 [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) | 取消下载、离线和恢复联网后复查。 |
| X40 | 17 个设计色与 9 个原生色的协议 | 保留 | 沿用原生主题协议与角色映射，新增面板沿用现有语义色。 [README.md](../../tools/xdesx/theme/README.md) · [ThemePalette.java](../../lorie-app/src/main/java/com/termux/x11/ThemePalette.java) | 明暗及不同系统强调色下继续核对对比度。 |
| X41 | 隐藏主题入口后旧外观值怎么办 | 保留 | 保留原有跟随系统、浅色和深色，未开放主题包切换。 [XdesxPanelState.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPanelState.java) · [panel-settings.h](../../lorie-app/src/main/assets/xdesx/panel-settings.h) | 旧偏好升级后检查手机和桌面。 |
| X42 | 折光、纯色与原有图片迁移 | 保留 | 保留折光浅深版本、单色、个人图片、适应与填满。 [panel-wallpaper.h](../../lorie-app/src/main/assets/xdesx/panel-wallpaper.h) · [XdesxActivity.java](../../lorie-app/src/main/java/com/termux/x11/XdesxActivity.java) | 旧背景在升级或解码失败时可恢复。 |
| X43 | 小组件需要独立的交互层 | 补齐 | 原生 AppWidgetHost 继续托管。桌面按应用搜索、预览、添加、锁定、还原位置、调整尺寸和确认移除。 [DesktopWidgets.java](../../lorie-app/src/main/java/com/termux/x11/DesktopWidgets.java) · [panel-widget-picker.h](../../lorie-app/src/main/assets/xdesx/panel-widget-picker.h) | 系统授权和提供方配置在手机完成。验证厂商组件、热插拔与低内存。 |
| X44 | 4K 背景与频繁重绘的性能预算 | 实机 | 绘制和传输有帧率限制，新增在应用 RemoteViews 前合并突发更新。空闲时不轮询。 [DesktopWidgets.java](../../lorie-app/src/main/java/com/termux/x11/DesktopWidgets.java) · [panel-wallpaper.h](../../lorie-app/src/main/assets/xdesx/panel-wallpaper.h) | 外接 4K，空桌面、静态、播放三组分别测帧耗时、PSS 与耗电。 |
| X45 | 多语言、读屏与原生尺寸 | 实机 | 沿用三语、控件可访问名称和原生缩放。新增桌面面板使用相同边距。 [panel-language.h](../../lorie-app/src/main/assets/xdesx/panel-language.h) · [XdesxPanelState.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPanelState.java) | 长英文、繁中、读屏、超窄屏及 300% 真机组合。 |
| X46 | 跨进程回执与旧面板兼容 | 补齐 | 面板状态保留原行序，屏幕边距行后附日期和输出摘要。旧格式仍可解析。音频沿用版本号校验。 [panel-status.h](../../lorie-app/src/main/assets/xdesx/panel-status.h) · [XdesxPanelState.java](../../lorie-app/src/main/java/com/termux/x11/XdesxPanelState.java) | 切屏、重启面板和旧状态文件交替，检查无失效回执。 |
