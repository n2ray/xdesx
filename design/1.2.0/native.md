# 1.2.0 原生进度

基线为 [v1.1.2](https://github.com/n2ray/xdesx/tree/v1.1.2)。[设计规范](design/index.html)描述目标，下面按实际接入情况跟进。[原生主题维护说明](../../tools/xdesx/theme/README.md)列出了生成和校验命令。

## 第一批

| 范围 | 已接入 | 仍需核验或接入 |
| --- | --- | --- |
| 主题 | 构建时生成 Java、GTK、WM 常量，沿用九色协议、明暗偏好和系统动态色 | 真机系统取色、旧配置升级、字体放大和高对比度 |
| 手机 | 开孔工具栏激活态、点阵触摸板、Fn 条和编辑器样式、「更多」分组和子页导航 | 真机开孔避让、直通、输入法和手势，多语言长文案，设备断开后的恢复 |
| 桌面 | 顶栏、图标任务组和数字角标、启动菜单、设置样式、窗口装饰、切换器和纯色选择 | 控制中心、通知、设置各页与完整交互稿继续逐项比对，保留原有功能入口 |
| 壁纸与组件 | 原有图片导入和缩放，纯色沿用 1×1 根窗口贴图 | 「折光」明暗图已入库，尚未改原生默认壁纸。先验证首帧与常驻内存，再接入默认图和桌面组件 |

## 回归范围

- 在仓库根目录执行 `sh tools/xdesx/theme/test.sh`、`sh lorie-app/src/test/keys/run.sh`、`sh lorie-app/src/test/lifecycle/run.sh` 和 `./gradlew :lorie-app:compileStandaloneDebugJavaWithJavac`。运行时打包需要本地 Android 工具链和锁定的依赖。
- Linux 上使用 GTK 3、libwnck、Xvfb 运行 `tools/xdesx/test-panel-events.sh`、`tools/xdesx/test-wm.sh`、`tools/xdesx/wm/test-gtk.sh` 和 `tools/xdesx/test-wm-restart.sh`。另用实际窗口管理器运行 `test-panel-updates.c`。关注最后一个窗口关闭时的引用释放、任务栏空状态和面板崩溃重启。
- 本轮空闲对照使用同一台 Linux ARM64 虚拟机，Xvfb 1600×960、24 位色，开启窗口分层，打开 5 个同进程 GTK 窗口。交替运行两版各 4 次，每次稳定后观察 4 秒，仅取面板子进程。1.1.2 与本批面板 PSS 中位数分别为 46,296 和 46,261 KiB，CPU 用户态与内核态计时增量均为 0 tick。此量级差异不作性能提升结论。取样早于关闭事件修复。
- 上述测试不覆盖 Android 实机功耗、GPU 合成、持续交互帧时间，也不等同于 [46 项审计](review/audit112/audit.csv) 全部验收。每次移植继续对照原功能、失败路径及恢复动作。
