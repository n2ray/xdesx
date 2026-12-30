# xdesx 1.3.4-beta.4 · Mac 屏幕共享

本目录保存小米 15 Ultra 上七轮实验的数值记录与阶段报告。产品候选提交为 `fd73fb3e7213fd843a0b3044a5de8b4a0b9fed74`，上版基线为 `8c456bc202abb342b81f1c09e41c4e8289b063c6`。这些是独立包实验结果，不能代替最终签名包的长期使用验证。

|轮次|问题|主要记录|
|---|---|---|
|[1](round-1/README.md)|显示路径、合成负载与实际共享|[本地对照](round-1/summary.csv) · [实际共享](round-1/live/readme.md)|
|[2](round-2/README.md)|音频时钟与高刷回退|[帧时间](round-2/frames.csv) · [显示模式](round-2/modes.txt)|
|[3](round-3/README.md)|低延迟音频与独立发送实验|[汇总](round-3/summary.txt) · [测试图](round-3/chartstats.txt)|
|[4](round-4/README.md)|解码、播放线程与抖动缓冲|[播放链路](round-4/pipeline.txt)|
|[5](round-5/README.md)|AAudio 回调、保音高追赶与收包周期|[周期](round-5/periodic.txt) · [链路对照](round-5/confirm.txt)|
|[6](round-6/README.md)|Mac Wi-Fi、AWDL 与 Tailscale|[网络对照](round-6/netreport.txt) · [恢复验证](round-6/gatewaycheck.txt)|
|[7](round-7/README.md)|真实到包时序重放、短队列和输出路径|[时序对照](round-7/scoreboard.txt) · [播放期限](round-7/deadline.txt) · [重放输入](round-7/replay.csv)|

候选版的「自适应音频与低延迟输入」默认关闭。开启后重新连接可使用第七轮 C 的共享 AAudio 路径和短队列保护。原生输出不可用时可回退 AudioTrack。独占输出、测试入口和采样代码均未纳入此配置。两项刷新请求独立控制，实际源帧率取决于发送端。

第七轮 AWDL 全程开启。C 操作期视频首包至上屏中位数为 22.36 ms，音画绝对偏差中位数为 127.59 ms，静观期偏差中位数为 0.57 ms。未验证触摸至远端响应的全链路延迟，持续交互的同步仍未达标。第六轮临时关闭 AWDL 的收益不计入日常配置。

各轮的 A 至 D 等标签仅适用于当轮。原始阶段说明中的本地脚本、补丁、安装状态和发布建议保留历史语境。本目录只归档数据和报告，不含密钥、媒体、原始设备日志或本地实验环境。时间戳按各轮说明解释，不能跨设备直接相减。CSV 统一为 LF 换行。在此目录运行 `shasum -a 256 -c SHA256SUMS` 可校验文件。
