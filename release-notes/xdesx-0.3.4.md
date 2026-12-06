## A fresh install works the first time

- Installing Ubuntu now has a third step after unpacking: xdesx's core and its updates are installed, then Ubuntu's base session (sound, microphone, camera) starts. The first program opens at once instead of waiting a minute on a hidden update.
- xdesk-core 14 brings python3 (xdesx's app launcher), gsettings (light and dark theme) and xfce4-terminal (programs that run in a terminal). Without them, programs did not open on a new Ubuntu.
- If the core cannot be installed, the install counts as failed and can be retried from the downloaded image, instead of leaving a system whose programs do not open.
- The phone's microphone is Ubuntu's default input on a new or reset Ubuntu. Before, browsers recorded the desktop's own sound.
- Resetting Ubuntu now gives a clean Ubuntu, home folder included. The downloaded image, the shared folder /mnt/xdesx, phone storage and xdesx's own settings (SSH keys, language, time zone) stay.

## Camera

- The phone's camera frames are turned, fitted and converted on the GPU.
- In a dim room the camera may slow down to its slowest frame rate to expose longer, as a webcam does, instead of staying black.

## Desktop

- Text copied in an Android app inside the desktop can be pasted in Ubuntu.
- A dialog in xdesx's panel or settings no longer blocks the launcher.
- The confirmation after changing the resolution or turning the screen stays in the middle of the new screen.
- The shared folder /mnt/xdesx appears in the file chooser's sidebar.
- Phone storage allowed while Ubuntu runs appears at once when no Linux program is open, else after a restart of Ubuntu, which xdesx says.
- Android 17: the desktop moves to an external display by moving its window, which Android 17 still allows.

## 新装第一次就能用

- 安装 Ubuntu 在解压之后新增第三步：安装 xdesx 核心组件和更新，然后启动 Ubuntu 的基础会话（声音、话筒、摄像头）。第一个程序马上就能打开，不用再等一分钟的后台更新。
- xdesk-core 14 补上了 python3（xdesx 的应用启动器）、gsettings（浅色/深色主题）和 xfce4-terminal（在终端中运行的程序）。缺少它们时，新装的 Ubuntu 打不开程序。
- 核心组件装不上时，这次安装算作失败，可以用已下载的镜像重试，不会留下一个程序打不开的系统。
- 新装或重置后，手机话筒就是 Ubuntu 的默认输入。之前浏览器录到的是桌面自己的声音。
- 重置 Ubuntu 现在会还原成全新的系统，主目录也一起清空。已下载的镜像、共享文件夹 /mnt/xdesx、手机存储和 xdesx 自己的设置（SSH 公钥、语言、时区）都会保留。

## 摄像头

- 手机摄像头的画面改由 GPU 旋转、缩放和转换格式。
- 光线暗时，摄像头可以像普通摄像头一样降低帧率、延长曝光，不再一片漆黑。

## 桌面

- 在桌面里的安卓应用中复制的文字，可以粘贴到 Ubuntu。
- xdesx 面板或设置里的对话框不再锁住启动器。
- 改分辨率或转屏后的确认框，会留在新屏幕的中间。
- 共享文件夹 /mnt/xdesx 显示在文件选择器的侧边栏。
- Ubuntu 运行时才开启的手机存储：没有打开的 Linux 程序时立即出现，否则在重启 Ubuntu 后出现，xdesx 会提示。
- Android 17：桌面改为移动窗口的方式移到外接显示器，Android 17 仍允许这种方式。
