## 显示与文字

- **新的显示档位**：界面大小 100% / 125% / 150% / 175% / 200% / 250% / 300%，渲染分辨率 原生 / 67% / 50%（67% 是整齐的 1.5 倍放大，比原来的 75% 更清楚）。手机内屏默认 50% 渲染、界面 125%，字比以前大。旧版本的档位会回到默认值。
- **缩放方式**：渲染低于原生时，可在「渲染分辨率」下面选择放大方式：关闭、清晰（双三次）、FSR（AMD FSR 1 边缘自适应放大）、像素。每块屏幕各自记住。
- **高分屏绘制**：界面大小 200% 及以上时，Ubuntu 的 GTK 程序按 2 倍（300% 时 3 倍）绘制图标和图片，和 GNOME 的高分屏做法一样。改界面大小后，设置和启动器立即按新大小重排。
- **字体**：xdesx 界面和 Ubuntu 程序的英文使用手机自己的界面字体（如 MiSans），中文使用 Noto Sans CJK，并针对放大显示调整了渲染。APK 不再内置字体，小了 8.4 MB。
- **小字优化字体（可选）**：「外观与语言」里可下载更纱黑体 UI（约 25 MB，SIL OFL 开源字体），专为屏幕小字微调，中文更清晰。
- 窗口标题栏在所有界面大小下都保持暗色主题；长下拉列表的滚动箭头也适配了暗色。
- 「关于与诊断」里显示当前 xdesx 的版本号。

## Mac 共享桌面

- **竖屏比例正确**：竖屏窗口、最大化和全屏都按手机屏幕比例申请画面。Mac 的高清模式需要至少 800×600 的桌面，不够时会按比例放大到这个尺寸，小窗口则改用普通清晰度，画面不再被横向压扁。
- **长时间离开后恢复**：离开 xdesx 一段时间再回来，如果 Mac 已经停止推流，会自动重新建立媒体流，不用再转屏。
- 连接中的提示卡片跟随界面大小，不再随渲染分辨率变大。

## 声音

- **消除规律性的轻爆音**：时钟漂移校正改为平滑地分摊到每次读取里，不再每秒一次性补上或删掉 8 帧。
- **减少零星爆音**：每个输出设备记住它需要的缓冲大小，下次直接从这个大小开始；缓冲缩小的间隔从 30 秒改为 10 分钟；Ubuntu 送来的声音偶尔变慢时，按缺多少补多少。

## Display and text

- **New display steps.** UI size 100 / 125 / 150 / 175 / 200 / 250 / 300%, render resolution native / 67% / 50% (67% is an even 1.5× scale, clearer than the old 75%). The phone's own screens default to 50% render at 125% UI, larger text than before. Values from earlier versions return to the defaults.
- **Scaling.** Below native render, choose how the desktop is scaled up, under the render resolution: Off, Sharp (bicubic), FSR (AMD FSR 1 edge-adaptive upscaling) or Pixel. Each screen remembers its own.
- **HiDPI drawing.** At 200% UI and above, Ubuntu's GTK programs draw icons and images at 2× (3× at 300%), as GNOME does on HiDPI screens. After a UI size change, settings and the launcher are laid out again at once.
- **Fonts.** Latin text in xdesx and in Ubuntu programs uses the phone's own UI font (such as MiSans), Chinese uses Noto Sans CJK, rendered for a scaled-up desktop. The APK no longer bundles a font and is 8.4 MB smaller.
- **Optional small-text font.** Download Sarasa UI SC (about 25 MB, SIL OFL) under Appearance: hinted for small text on screens, with clearer Chinese.
- Window title bars stay dark at every UI size, and long menus' scroll arrows follow the dark theme.
- About & Diagnostics shows the xdesx version.

## Mac Screen Sharing

- **Portrait in the right shape.** Portrait windows, maximized and fullscreen ask for a picture in the screen's proportions. The Mac's HiDPI modes need a desktop of at least 800×600; smaller ones grow to that in the same shape, and small windows use 1×, so the picture is no longer squeezed.
- **Recovers after a long absence.** Returning to xdesx after a while, if the Mac has stopped streaming, its media is restarted without turning the screen.
- The connecting card follows the UI size instead of growing at lower render resolutions.

## Sound

- **Regular light clicks removed.** Clock drift is now corrected smoothly across reads instead of adding or cutting 8 frames once a second.
- **Fewer occasional clicks.** Each output remembers the buffer it needed and starts there; the buffer shrinks after 10 minutes without an underrun instead of 30 s; when Ubuntu's sound runs short, the correction adds as much as is missing.
