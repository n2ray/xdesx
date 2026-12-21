# xdesx 1.2.0 双屏设计评审包

以已发布的 1.1.2 为基线。在本目录运行 `node pack.cjs --updates` 生成离线页，然后用浏览器打开 [设计规范](design/index.html)。规范支持明暗对照和场景跳转。1.2 的手机与桌面跟随系统明暗，产品内不开放主题切换。

| 入口 | 用途 |
| --- | --- |
| [1.1.2 正式版对照审计](review/audit112/index.html) · [CSV 清单](review/audit112/audit.csv) | 按优先级和模块查看 46 项差异及移植风险，附正式源码位置、浏览器观察与验收步骤 |
| [功能键编辑](xdesx.html?demo=editKeys&mode=portrait) · [横屏](xdesx.html?demo=editKeys&mode=landscape) | 横滑切换方案，「＋」新建或复制，「更多」管理方案。轻点按键换区，长按拖动排序，自动保存 |
| [壁纸对照](wallpapers.html) | 默认「折光」随系统明暗切换，可预览外屏、超宽屏与竖屏裁切，下载 [WebP 图片](assets/wallpapers/)。在[桌面背景](xdesx.html?demo=wallpaper)中可固定明暗版本、导入本地图片或用预设、取色器和色值设置纯色 |
| [组件预览](components.html) | 独立单文件，分为[按钮与控件](components.html#buttons)、[配色](components.html#colors)和[图标](components.html#icons)。每套主题配置 17 组明暗值，组件色由基础色自动生成。壁纸不参与配色统计。应用图标、演示内容和通用叠色按来源折叠，可搜索或展开。点击色块或图标复制色值或标识。样例只演示交互状态 |
| [双屏原型](xdesx.html) | 独立单文件，顶部选择有线外屏、手机横竖屏、开孔与场景。窄屏通过下方按钮切换正在查看的屏幕 |
| [显示设置](shots/status-dropdowns.png) · [控制中心](shots/status-quick.png) · [Mac 设备管理](shots/design-devices.png) | 桌面设置分为 10 类，网络由 Android 管理，从[其它设备](shots/status-remote.png)打开 Mac 屏幕共享，列表下方可查看高性能共享要求和连接步骤 |
| [摄像头与工具条](cutouts.html) | 常规、全屏和最多按钮，比较短边宽度、开孔、双向横屏和溢出项 |
| [更新流程](updates.html) | 进入检查更新，查看下载、取消、重试和等待安装状态 |
| [任务栏窗口分组](shots/task-overflow.png) | 单窗口无角标，2–9 个窗口显示圆形数字角标，10 个起显示实心点。悬停、读屏或打开窗口列表可查看准确数量 |
| [竖屏键盘](shots/portrait-ime-light.png) · [横屏触控板](shots/controller-wide.png) · [横屏浮条](shots/fn-overlay-dark.png) · [启动菜单](shots/launcher-light.png) · [手机更多](shots/more.png) · [双屏入口分工](shots/phone-more-wired.png) | 查看 Fn 布局、工具条状态及手机与桌面的入口分工 |
| [浅色](shots/design-pair.png) · [深色](shots/design-pair-dark.png) | 双屏固定评审样张 |
| [基线与迁移](review/基线与迁移.md) | 已覆盖入口、原生移植约束和待真机核验项 |
| [界面状态审计](review/界面状态审计.html) · [验证结果](review/验证结果.json) | 常驻入口与状态规则、浏览器脚本结果 |

**原生 beta.2 的小组件和弹层以[原生规范](native.md)为准。** 桌面现在使用 Android 标准小组件，早期自绘时钟及媒体控制仅保留在历史原型中。

原型使用示例数据。请勿输入真实凭据。部分偏好和自选壁纸副本仅保存在当前浏览器。切换场景会改变演示状态。设计中的设备配对、输入直通、SSH、系统更新、Linux 配置工具和 Android 小组件都不执行真实系统操作。组件预览的经典配色和手机取色样本仅供评审。当前交互稿以简体中文展示。

## 编辑与生成

修改 [主题参数](design/tokens.json)、样式或脚本后，在本目录运行 `node pack.cjs --updates`。构建脚本会检查配色对比度，并重新生成共享样式和四个单文件页面。组件预览与桌面共用 [元素模板](elements.js)、[工具条](toolbar.js) 和样式表。[组件索引生成脚本](design/catalogue.cjs) 提取固定色和静态操作，动态按钮按类型在 [控件示例](design/samples.js) 中展示。[源码入口](index.html) 用于直接预览开发版本。手机、外屏与规范共用生成的 design/tokens.css。

在浏览器测试专用会话中，用本目录作为本地 8473 端口服务根目录。脚本与启动方法见 [回归说明](review/基线与迁移.md)。这份评审包不含 APK。


## 原生接入与验收

[原生进度与验证范围](native.md) · 规范记录交互目标。审计清单和截图记录评审时的状态，原生进度按提交和测试确认。HTML、截图和审计数据不打入 APK。

- 原生基线为 `v1.1.2`。分支 `ui/1.2.0` 保留外观偏好、系统配色、九色通信格式、已有按键方案及连接状态决定的操作。预览中的主题样本只供评审。
- 共享尺寸和色位在 `design/tokens.json` 编辑。原生映射、生成方法和兼容约束见 [原生主题](../../tools/xdesx/theme/README.md)。提交时一并更新 CSS、Java 和 C 的生成文件。
- 在仓库根目录运行 `python3 -m http.server 8473 --bind 127.0.0.1 --directory design/1.2.0` 可供评审脚本访问。`review/*.js` 是接收 Playwright Page 的函数表达式，截图写入工作区的 `output/playwright/1.2.0`。
- 每批对照 [1.1.2 功能清单](review/audit112/audit.csv) 检查入口、权限、失败恢复、三种语言和旧配置。覆盖无外屏、有线、无线、横竖屏、开孔、输入法和键鼠直通。手机必须能独立处理外屏失效和退出会话。
- 同一设备、分辨率、刷新率及负载下对比 1.1.2。分别观察空闲唤醒与 CPU、启动时间、PSS、窗口拖动和输入帧耗时、掉帧及 GPU 合成负载。禁止为视觉效果新增常驻刷新、模糊滤镜或整屏中间层。编译与像素测试不能替代真机性能对比。
