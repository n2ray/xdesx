# xdesx 内置主题

1.2.0 的原生界面与[双屏规范](../../../design/1.2.0/README.md)共用 `design/1.2.0/design/tokens.json` 中的简约配色及关键尺寸。保留 `ClassicTheme` 类名和 1.1.2 调用接口。没有新增偏好项、后台服务或运行时主题文件。

## 修改方法

共享参数在规范中编辑，原生映射在 `native.json` 编辑。修改后在仓库根目录运行以下命令，生成文件与规格一起提交。Gradle 的 `:lorie-app:checkXdesxTheme` 在构建前检查三份生成文件，避免 Java、面板和 WM 只更新其中一端。

```sh
node design/1.2.0/pack.cjs --updates
python3 tools/xdesx/theme/generate.py
sh tools/xdesx/theme/test.sh
```

预览使用 Node.js，原生生成只使用 Python 标准库。测试另需 JDK、C 编译器、pkg-config 和 GTK 3 开发包，无需显示器。窗口和输入回归分别使用 `sh tools/xdesx/test-wm.sh`、`sh lorie-app/src/test/keys/run.sh` 和 `sh lorie-app/src/test/lifecycle/run.sh`。

## 数据和职责

- `palette` 按原来的九种用途定义系统颜色名、浅色和深色备用色阶。内置 RGB 由规范的 `native` 映射经 `component` 解析到 `themes.simple`。顺序由生成器的 WIRE 锁定。面板状态仍为 54 个十六进制字符，无分隔符和透明通道。不要直接扩展此字段。
- `controls` 引用共享色位或使用浅色、深色两列 ARGB，保留透明通道。它包括手机启动阶段的颜色及不随动态配色变化的状态色。Android 的 Style 仍是旧调用方入口，ThemePalette 按原规则逐项解析系统色，未提供的项目使用备用色阶或内置值。初始化后的九种动态颜色覆盖对应的启动值。GTK 的退出操作与手机共用 quit。
- `metrics` 的单位见名称后缀。FLOAT_ALPHA 是 0 至 255 的背景不透明度。PhoneControlBar 只布局已有按钮，按钮可见条件和操作仍由 XdesxPhoneControls 管理。手势识别和键盘事件不读取配置文件。
- `window` 引用共享色位或使用浅色、深色两列 RGB。窗口装饰和 Alt+Tab 共用 WindowTheme。维持现有明暗同步，选中项使用规范的主操作色，不把手机动态强调色强加给窗口或第三方应用。

现有 appearance 值 0、1、2 分别代表跟随系统、浅色、深色。更换系统配色时，即使明暗值不变，仍按九色内容刷新手机控件和 GTK 样式。调试时应覆盖缺失系统色、相同明暗下更换配色、旧的 panel-state、输入法弹出、横竖屏切换和拔插外屏。
