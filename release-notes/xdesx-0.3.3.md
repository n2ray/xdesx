## Sound, microphone and camera in Ubuntu

- Ubuntu's sound now runs on PipeWire, as on a current Ubuntu PC. Programs that use PulseAudio keep working unchanged, and sound no longer breaks up for programs that ask for the default latency.
- The phone's microphone is a microphone in Ubuntu. It turns on only while a program records, and Android shows its usual indicator. The first time a program wants it, xdesx asks for the permission.
- The phone's front and back cameras are cameras in Ubuntu, for browsers and video calls (PipeWire camera; V4L2 programs through `pw-v4l2`). They turn on only while a program uses them, and the picture follows the way you hold the phone, whatever xdesx's own orientation.
- A stream a program leaves unconnected is connected to the speakers. This fixes no sound on the second start of a game through Steam.
- Ubuntu's base session (sound, microphone, camera, portals) starts with the desktop, so the first program opens as fast as the next ones.
- An update brings in xdesk-core 13, which adds PipeWire's V4L2 bridge on existing installations.

## Upkeep and fixes

- `/tmp` and `/dev/shm` are emptied when Ubuntu starts with nothing running, like after a reboot on a PC. On the test phone they had grown to 5.7 GB. Removing Ubuntu now removes its `/tmp` too.
- Stale X locks, old window sockets, old app icons and overlong logs are cleaned up.
- A reset only reuses the downloaded Ubuntu image if it is the current revision.
- Mac screen sharing no longer keeps playing silence (less battery).
- Electron apps such as VS Code start in Ubuntu.

## Ubuntu 里的声音、话筒和摄像头

- Ubuntu 的声音改用 PipeWire，和现在电脑上的 Ubuntu 一样。使用 PulseAudio 的程序无需任何改动，按默认延迟播放的程序也不再断断续续。
- 手机话筒可以作为 Ubuntu 的麦克风使用。只在有程序录音时才打开，系统会照常显示麦克风指示。程序第一次使用时，xdesx 会申请录音权限。
- 手机前后摄像头可以作为 Ubuntu 的摄像头，供浏览器和视频会议使用（PipeWire 摄像头；V4L2 程序可通过 `pw-v4l2` 使用）。只在有程序使用时才打开；画面方向跟随你拿手机的方向，与 xdesx 自身的方向无关。
- 程序没有接上输出的音频流会自动接到扬声器，修复了通过 Steam 第二次启动游戏时没有声音的问题。
- Ubuntu 基础会话（声音、话筒、摄像头、桌面门户）随桌面一起启动，第一个程序也能和之后的程序一样快打开。
- 系统更新会带来 xdesk-core 13，为已有安装补上 PipeWire 的 V4L2 桥接。

## 维护与修复

- Ubuntu 在没有程序运行时启动，会清空 `/tmp` 和 `/dev/shm`，相当于电脑重启后的效果。测试手机上这两处曾累积到 5.7 GB。删除 Ubuntu 时也会一并删除它的 `/tmp`。
- 自动清理残留的 X 锁文件、旧窗口接口文件、旧应用图标和过长的日志。
- 重置时只在已下载的 Ubuntu 镜像是当前版本时才复用。
- Mac 共享桌面不再持续播放静音，更省电。
- VS Code 等 Electron 应用可以在 Ubuntu 中启动。
