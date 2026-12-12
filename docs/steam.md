# Steam on xdesx 0.3.1 · Steam 安装指南

## 中文

先在 **全局设置 → Linux** 安装 Ubuntu 核心，打开 xdesx 的 Ubuntu 桌面终端。以平时玩游戏的用户（默认 `xdesk`）运行下方命令，只有安装系统依赖和设置 FEX 路径时使用 `sudo`。Steam 库和 Wine 前缀放在 Ubuntu 主目录，保留符号链接。如果 Steam 已经能登录，想添加 Proton，直接跳到[第 4 步](#proton)。

## English

Install the Ubuntu core under **Global Settings → Linux** and open a terminal in the xdesx Ubuntu desktop. Use your regular desktop account (normally `xdesk`). Use `sudo` only for system packages and the FEX path. Keep the Steam library and Wine prefixes in the Ubuntu home directory so symlinks work. If Steam already runs, go straight to [step 4](#proton).

| File · 文件 | Purpose · 用途 |
| --- | --- |
| [xdesx.apk](https://github.com/n2ray/xdesx/releases/download/v0.3.1/xdesx.apk) · [SHA256SUMS](https://github.com/n2ray/xdesx/releases/download/v0.3.1/SHA256SUMS) | Android app · 安卓安装包 |
| [Ubuntu core r2](https://github.com/n2ray/xdesx/releases/download/xdesx-ubuntu-apps-r2/xdesx-ubuntu-apps-arm64.tar.gz) | ARM64 desktop environment downloaded by xdesx · 应用内下载的 Ubuntu 核心 |
| [Valve Steam ARM64 bootstrap ZIP](https://client-update.steamstatic.com/bins_linuxarm64_linuxarm64.zip.c13c3c67a90a36b03e371fa4604e85c799513b69) · [Valve manifest](https://client-update.fastly.steamstatic.com/steam_client_publicbeta_linuxarm64) | Client for the phone CPU. Valve updates the filename and SHA-256 together under `bins_linuxarm64_linuxarm64`. · 手机使用的 ARM64 客户端，更新后的文件名和 SHA-256 见清单同名条目。 |
| [FEX Ubuntu 24.04 SquashFS](https://rootfs.fex-emu.gg/Ubuntu_24_04/2026-08-11/Ubuntu_24_04.sqsh) · [FEX image index](https://rootfs.fex-emu.gg/RootFS_links.json) | x86-64 and i386 libraries for Steam’s FEX runtime · Steam 的 FEX 运行时所需的 x86-64 和 i386 库 |
| [DroidDeck-Proton 11-14.2 aarch64](https://github.com/Droid-Deck/DroidDeck-Proton/releases/download/DroidDeck-Proton-11-14.2/DroidDeck-Proton-11-14.2-aarch64.tar.gz) · [SHA-512](https://github.com/Droid-Deck/DroidDeck-Proton/releases/download/DroidDeck-Proton-11-14.2/DroidDeck-Proton-11-14.2-aarch64.sha512sum) | Optional Windows game compatibility tool · 可选的 Windows 游戏兼容工具 |

**One command instead of steps 1–4 · 一条命令完成第 1–4 步**

```sh
curl -fsSL https://raw.githubusercontent.com/n2ray/xdesx/main/linux/steam/install-steam.sh | sh -s -- --proton
```

Run it in the Ubuntu desktop terminal as your normal account; it asks for `sudo` only where the steps below do, keeps what is already installed, and adds the command `xdesx-steam` and the menu entry **Steam (xdesx)** to start Steam. Leave out `--proton` to skip DroidDeck-Proton. The steps below are what it runs.

在 Ubuntu 桌面终端用平时的账户运行；只在下面步骤需要的地方用 `sudo`，已装好的部分会保留，并加上启动命令 `xdesx-steam` 和菜单项 **Steam (xdesx)**。不加 `--proton` 则不装 DroidDeck-Proton。下面各步就是它执行的内容。

<a id="install"></a>

## 1. Prepare Ubuntu · 准备 Ubuntu

Run each block in the same Ubuntu terminal. The commands target a fresh Steam installation. If you already have the corresponding component, keep it and skip its installation block. Allow room for the archives, extracted files and your games.

在同一个 Ubuntu 桌面终端逐段运行。以下是首次安装的路径；已有的组件可直接沿用，跳过对应安装步骤。请预留下载、解压和游戏所需的空间。

```sh
sudo apt update
sudo apt install ca-certificates curl libarchive-tools squashfs-tools \
  libibus-1.0-5 libopenal1 libva2 libgtk2.0-0t64 libnm0 libnspr4 libnss3 libsdl2-2.0-0 lsof
mkdir -p "$HOME/Downloads/xdesx-steam"
cd "$HOME/Downloads/xdesx-steam"
```

That list is exactly what the client's own binaries need and the image does not ship: the sonames the ARM64 ELFs Valve installs link against, plus the libraries they load by name (GTK 2 for the menus and the tray, libnm for the network state, NSS for the browser helper's certificates, SDL2 for the update window). `linux/check/steam-check.sh` re-runs that scan on an installed system and prints PASS/FAIL/NOTE, so a missing package shows up there instead of as a client that starts and dies.

这份列表正好是客户端自身二进制需要、而镜像没有提供的部分：Valve 安装的 ARM64 ELF 所链接的全部 soname，加上它们按名字加载的库（菜单和托盘图标的 GTK 2、网络状态的 libnm、浏览器组件的 NSS 证书库、更新窗口的 SDL2）。装好后可运行 `linux/check/steam-check.sh` 重跑这个扫描，逐项输出 PASS/FAIL/NOTE——缺包会显示为 FAIL，而不是启动后闪退。

## 2. Install the FEX image · 安装 FEX 镜像

If `/usr/share/guestos/fex-mesa/usr/lib/i386-linux-gnu` already exists alongside `x86_64-linux-gnu`, continue to step 3. Steam includes the FEX executable. This image supplies its Linux libraries.

如果 `/usr/share/guestos/fex-mesa/usr/lib/` 下已有 `i386-linux-gnu` 和 `x86_64-linux-gnu` 两个目录，可直接进入第 3 步。Steam 提供 FEX 程序，此处只需准备它使用的 Linux 库。

```sh
curl -fL --retry 3 -o Ubuntu_24_04.sqsh 'https://rootfs.fex-emu.gg/Ubuntu_24_04/2026-08-11/Ubuntu_24_04.sqsh'
rootfs="$HOME/.local/share/fex-rootfs/Ubuntu_24_04"
mkdir -p "$(dirname "$rootfs")"
printf '%s  %s\n' 2854b06d3ff1b8f6e526135bfb6dd5b7b30ab3ab73e79ae933a3d9fed959a178 Ubuntu_24_04.sqsh | sha256sum -c - &&
  unsquashfs -no-xattrs -d "$rootfs" Ubuntu_24_04.sqsh &&
  test -d "$rootfs/usr/lib/i386-linux-gnu" &&
  test -d "$rootfs/usr/lib/x86_64-linux-gnu" &&
  sudo mkdir -p /usr/share/guestos &&
  sudo ln -sT "$rootfs" /usr/share/guestos/fex-mesa
```

## 3. Install and launch Steam · 安装并启动 Steam

```sh
steam="$HOME/.local/share/Steam"
curl -fL --retry 3 -o steam-arm64.zip 'https://client-update.steamstatic.com/bins_linuxarm64_linuxarm64.zip.c13c3c67a90a36b03e371fa4604e85c799513b69'
printf '%s  %s\n' 3facfd9bd9f046bdeb3e0765e031df4cc7d2b1237dba9d807e443cdb1bde6634 steam-arm64.zip | sha256sum -c - &&
  mkdir -p "$steam/package" "$HOME/.steam" &&
  bsdtar -xf steam-arm64.zip -C "$steam" -s ',\\,/,g' &&
  chmod +x "$steam/steamrtarm64/steam" &&
  printf 'publicbeta\n' > "$steam/package/beta"
for link in root steam; do
  [ -e "$HOME/.steam/$link" ] || ln -sT "$steam" "$HOME/.steam/$link"
done
[ -L "$HOME/.steam/sdkarm64" ] || ln -sT "$steam/linuxarm64" "$HOME/.steam/sdkarm64"
```

Launch from the Ubuntu desktop terminal so Steam inherits the X display and the selected graphics driver. Let it download the remaining client files and sign in. Use this same block next time you start Steam.

在 Ubuntu 桌面终端启动 Steam，让它继承当前 X 显示和驱动设置。等它下载其余客户端文件后登录。以后启动 Steam 也可以运行这一段。

```sh
(
  cd "$HOME/.local/share/Steam" || exit 1
  unset SDL_DYNAMIC_API
  export FEX_ENV="LD_LIBRARY_PATH=/usr/share/guestos/fex-mesa/usr/lib/x86_64-linux-gnu:/usr/share/guestos/fex-mesa/usr/lib/i386-linux-gnu"
  export LD_LIBRARY_PATH="$PWD/steamrtarm64${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  exec /usr/local/bin/xdesx-wine-vulkan "$PWD/steamrtarm64/steam"
)
```

<a id="proton"></a>

## 4. Add DroidDeck-Proton · 添加 DroidDeck-Proton

Choose **Steam → Exit**. Run the following in the Ubuntu desktop terminal under the same account. The archive already contains the top-level directory `DroidDeck-Proton 11-14.2`.

先在 Steam 菜单选「退出」。用刚才登录 Steam 的 Ubuntu 用户运行下面的命令。压缩包自带名为 `DroidDeck-Proton 11-14.2` 的文件夹，直接解压即可。

```sh
mkdir -p "$HOME/Downloads/xdesx-steam"
cd "$HOME/Downloads/xdesx-steam"
base='https://github.com/Droid-Deck/DroidDeck-Proton/releases/download/DroidDeck-Proton-11-14.2'
name=DroidDeck-Proton-11-14.2-aarch64
tools="$HOME/.local/share/Steam/compatibilitytools.d"
curl -fLO "$base/$name.tar.gz" &&
  printf '%s  %s\n' 13902d56c8fc906ed99f43b2144e9075da7fb40bd46fedf01eb92111c4b20173 "$name.tar.gz" | sha256sum -c - &&
  mkdir -p "$tools" &&
  tar -xzf "$name.tar.gz" -C "$tools" &&
  ls "$tools/DroidDeck-Proton 11-14.2/compatibilitytool.vdf"
```

Restart Steam. Open the game’s **Properties → Compatibility**, enable **Force the use of a specific Steam Play compatibility tool**, then select **DroidDeck-Proton 11-14.2**. If it is missing, check the manifest path printed above and fully restart Steam. On first launch, allow Steam to download the runtime it requests.

重启 Steam，打开游戏的 **属性 → 兼容性**，勾选「强制使用特定 Steam Play 兼容性工具」，选择 **DroidDeck-Proton 11-14.2**。如果列表里找不到它，先核对上面最后一行的文件路径，再彻底退出并重启 Steam。首次启动游戏时，允许 Steam 下载所需运行库。

## Moving Steam's window · 移动 Steam 窗口

Steam's window asks for no window-manager decorations and draws its own title bar, so it can only be moved
by the request its client makes for it (`_NET_WM_MOVERESIZE`, from the SDL3 hit test its compositor window
installs). On X11 that request never happens: Steam puts a CEF child window over the whole client area and
that window takes the button press before the client's own hit test code runs (measured on 0.3.8-beta.43-
era clients: the SDL window selects no button events at all, the child selects ButtonPress/ButtonRelease/
Motion, and a press in the title strip never reaches the window). Dragging Steam's own title bar therefore
does nothing, with any window manager — this is Steam's own bug, not the desktop's.

To move the window: hold **Alt** and drag it anywhere (xfwm4's easy-click, the modifier `easy_click` names),
or let the window manager draw a title bar for its window class (`steamwebhelper`/`steam`).

Steam 自己画标题栏、不要求窗口管理器画边框，所以移动窗口只能靠它自己发的请求（SDL3 hit test 发出的
`_NET_WM_MOVERESIZE`）。在 X11 上这个请求根本不会发生：Steam 在内容区里放了一个 CEF 子窗口，按键先被这个
子窗口拿走，客户端自己的 hit test 代码收不到（实测：SDL 窗口本身没有选中任何按键事件，子窗口选中了
ButtonPress/ButtonRelease/Motion，标题栏上的按下也到不了该窗口）。所以拖 Steam 自己的标题栏没有任何反应，
换任何窗口管理器都一样，这是 Steam 自身的问题，不是桌面的问题。

要移动窗口：按住 **Alt** 拖动（xfwm4 的 easy click，修饰键由 `easy_click` 指定），或者让窗口管理器按窗口类
（`steamwebhelper`/`steam`）给它画标题栏。

## Game notes · 游戏实测

- **Escape from Duckov · 逃离鸭科夫** (AppID 3167020). On Xiaomi 15 Ultra, entering a level worked with Turnip and Steam’s ARM64 Proton Experimental. Select Turnip for the game in Compatibility Profiles and add `/usr/local/bin/xdesx-run -- %command%` in Steam’s game launch options. 小米 15 Ultra 实测使用 Turnip 和 Steam 自带的 ARM64 Proton Experimental 可进入关卡。给游戏单独选 Turnip 后，在 Steam 游戏启动选项中填入上述命令，让配置生效。
- **Counter-Strike 1.6** (AppID 10). On 2026-12-10 (0.3.8-beta.42, a fresh Steam from `linux/steam/install-steam.sh`) the Windows client started with only **Compatibility → DroidDeck-Proton 11-14.2** set: no launch options and no environment variables. For physical input, focus the game on the external display and enable **Input Passthrough** on the phone. 2026-12-10 实测（0.3.8-beta.42，用安装脚本全新安装的 Steam）：只需在兼容性里选 DroidDeck-Proton 11-14.2，不加启动选项、不设环境变量即可启动；外屏聚焦游戏后在手机开启「键鼠直通」即可操作。
- **Townscaper** (AppID 1291340). On 2026-12-10 (0.3.8-beta.42, fresh Steam from `linux/steam/install-steam.sh`) the 32-bit Windows build started with only **Compatibility → DroidDeck-Proton 11-14.2** set, GPU-accelerated D3D11. 2026-12-10 实测：只需在兼容性里选 DroidDeck-Proton 11-14.2 即可运行，D3D11 硬件加速。
