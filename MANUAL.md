# xdesx user manual

[简体中文](MANUAL.zh-CN.md) · [Website](https://xdesx.app/en/) · [Download for Android](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [Release notes](https://github.com/n2ray/xdesx/releases/latest)

**Start with just the phone.** Open two Android apps side by side. Install the built-in Ubuntu environment when you need Linux software. If you have a compatible Mac, bring its desktop into another window. You can try all three on the phone before deciding whether to connect a bigger screen.

![An Android calculator and an Ubuntu terminal on the phone desktop](docs/img/xdesx-desktop.png)

## 1. Install and activate

Use an ARM64 phone running Android 11 or later. Install **xdesx.apk** on it. No root is required. The optional **xdesx-receiver.apk** goes on the device receiving a wireless stream.

To send keyboard and pointer input to other Android apps, xdesx needs an input service. Choose one method.

- **Wireless debugging.** Connect to Wi-Fi. On the activation page, tap **Open wireless debugging settings**. In Android Developer options, turn on **Wireless debugging** and choose **Pair device with pairing code**. Keep the dialog open. Enter its **six digits** in the xdesx notification. If notification input is unavailable, open xdesx in split screen or a floating window. If asked for the port, use the number after the colon in that pairing dialog.
- **Shizuku.** If Shizuku is already running, select **Use Shizuku instead** and approve xdesx in Shizuku.

On HyperOS, enable **USB debugging (Security settings)** if prompted. After rebooting the phone, reopen xdesx and check **More → Connection & Permissions**. Reactivate the service if necessary. Repeat pairing if Android has forgotten the key.

If xdesx cannot find a wireless debugging connection port, it keeps your pairing. Switch to another Wi-Fi network and tap **Retry wireless activation**. If Shizuku is running, tap **Use Shizuku instead** to grant access. When Shizuku is already authorized and running, xdesx can use it directly.

**Updates.** When you open xdesx, it looks for a new public release at most once a day and tells you about each one once. You can also open **More → Check for updates** at any time to read what is new or tap **Download and install**, then confirm in Android's own dialog. The first time, Android asks you to allow xdesx to install apps. An update ends the desktop, so save your work first. Your Ubuntu environment stays. The input service moves to the new version by itself, without Wi-Fi or another activation. To stop the automatic check, turn off **Check once a day** on the same page. The wireless receiver is updated separately.

## 2. Choose a screen

| Where you want the desktop | What to do |
| --- | --- |
| Phone | Open **More → Use desktop on phone**. Try the X menu at the top left. |
| Wired monitor | Use a phone with video output and a compatible USB-C cable or HDMI adapter. A charging cable alone may carry no video. Use the phone as a touchpad or attach a keyboard and mouse. |
| Wireless display | Install the [Android receiver](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) on the other device. Follow the pairing steps below. |
| A browser, such as on an iPad | Open **More → Wireless display** and turn on **Allow a browser to connect**. Then follow the [browser steps](#show-and-use-the-desktop-in-a-browser) below. |

Wired and wireless displays show the **same external desktop**. A wired display comes first: plug one in and the desktop moves there, the wireless display ends, and it does not reconnect by itself when you unplug. Use a receiver or a browser, one at a time. After either ends you can continue on the phone. **More → End Session** closes all desktop windows, so save your work before using it.

### Pair a wireless display

1. Open **XDesk Receiver** on an Android projector, TV box, tablet or second phone. That is the receiver's launcher name. Put both devices on the same trusted network.
2. On the sending phone, choose **More → Wireless display**. Select the receiver or choose **Enter address** and type the address displayed on it.
3. Enter the **four digits on the receiver** on the phone. The six-digit code from Android settings is only for initial activation.
4. To disconnect, return to **Wireless display** and tap **Disconnect**, or exit the receiver. To remove an old pairing, open the receiver's options. [Receiver instructions](receiver/README.md)

To touch the desktop directly, update both apps and enable return input on the Android receiver. After connecting, turn on **More → Wireless display → Allow receiver touch** on the phone for this session. Use the receiver toolbar to switch between direct touch and touchpad mode.

### Show and use the desktop in a browser

1. In **More → Wireless display**, turn on **Allow a browser to connect**. Open one of the listed addresses in a browser on the same network or your Tailscale. The desktop takes the shape of the browser's window, up to 2560 pixels wide or high. Tap the picture once for sound.
2. A browser can only watch at first. To work the desktop from it, wait until it is connected and turn on **Let it use the desktop** on the same page of the phone. The phone remembers that browser.
3. On a tablet, the page's toolbar switches between touch and trackpad, with the same gestures as on the phone. On a computer, use its own mouse, keyboard and input method. Shortcuts the browser or system keeps for itself, such as Ctrl+W, Ctrl+T and Alt+Tab, do not reach the desktop.
4. Turn the switch off when you are done. **There is no pairing code and no encryption.** While it is on, anyone who can reach the address sees the desktop, so use it only on your own network. It also ends with xdesx.

Click the arrow at the top center of the page to open the toolbar. Click it again or click the picture to close it. When a remote app is fullscreen, **Restore window** replaces **Show desktop**. It restores only the app. The separate fullscreen button controls the browser.

On an iPad, Safari works best. For real full screen in Chrome, add the page to the Home Screen and open it from its icon.

## 3. Open and manage windows

Open the **X** menu. Choose **Android** and launch Calculator, then open a second app. Drag a title bar to move a window. Select its button in the top panel to switch back. Right-click a launcher entry to add it to **Favorites**. Right-click a task in the panel for window actions.

Tap **Exit Fullscreen** on the phone toolbar or press Super+F11 on a physical keyboard connected to the phone to return to a window and keep the app running. To close a native fullscreen app, use **More → Quit App** on the phone. Use **More → Toolbar help** for the controls available in the current mode.

| Phone touchpad | Action |
| --- | --- |
| Move three fingers together | Drag a window or selection |
| Swipe left or right with four fingers | Switch apps |
| Swipe up with four fingers | Preview local windows, or open Mission Control on the Mac |
| Swipe down with four fingers | Show the local desktop, or the current Mac app's windows |

With the phone in landscape, the trackpad button on the toolbar switches between a trackpad and touching the desktop directly.

Use **Keyboard** for the phone input method. Customize the function key strip under **More**, where you can also keep several named sets of keys and tap a tab to switch. If audio is playing on the wrong device, check **More → Audio output**.

### Widgets and wallpaper

1. Right-click a blank part of the desktop and choose **Add widget**. Browse by app or search by name, then select a preview. Complete any Android authorization or setup prompts on your phone. The available widgets come from apps installed on the phone.
2. Drag a widget to a free grid position. Widgets snap into place without overlapping. Use the mouse wheel or scroll with two fingers on the touchpad in lists such as calendars and mail. Open **Desktop widgets** to resize supported widgets, lock their positions or remove them. If a widget will not move, turn off **Lock widget position**.
3. Portrait and landscape on the phone have separate layouts. External displays keep their own layouts by display identity. Reconnect the original display to change or remove its widgets. Check the visible widgets before sharing a desktop. Other people may see messages or appointments.

In **Settings → Wallpaper**, set Refraction to follow the system, select its light or dark version, or choose a picture or solid color. The touchpad now uses one acceleration curve automatically.

## 4. Run Ubuntu software on the phone

1. In the desktop's X menu, open **Settings → Ubuntu / Linux → Install Ubuntu**. Use Wi-Fi and leave space for the download, unpacked system and apps.
2. Open **X → Linux** and launch a terminal. To install a file manager, run these commands inside Ubuntu.

   ```sh
   sudo apt update
   sudo apt install thunar
   ```

3. Open Thunar from the Linux menu. If a newly installed application is missing, use **Refresh Linux Applications** in the Linux settings. You can also run `thunar` in the terminal.
4. Copy text from an Android app and paste it into a Linux text editor. Some Qt applications need an additional input method such as fcitx5 for Chinese text.

**Graphics.** Start with the default driver. On compatible hardware, the Qualcomm driver becomes available after a successful test in Linux settings. Save your work before restarting Ubuntu to apply a driver change. A restart closes Linux apps but keeps Android and Mac windows open.

### Files, backups and remote access

| Location | When to use it |
| --- | --- |
| `/home/xdesk` | Ubuntu's home directory. Keep Linux projects and settings here. The account name is `xdesk`. |
| `/mnt/xdesx` | Exchange files with Android. Save a file here in Ubuntu, then select **xdesx** in Android's system file picker. Copy important files outside the app before uninstalling. |
| `/mnt/phone` | Optional access to public phone storage. After granting access, restart Ubuntu and any running SSH service. Linux apps and SSH sessions can now change or delete these files. |

For **Remote Login (SSH)**, add your other device's OpenSSH **public** key under Linux settings, then enable SSH. By default, only the phone can connect. For another device on a trusted network, enable **Allow connections over LAN or VPN** and use the command shown for the phone’s network address. Keep the private key on the other device. Disable SSH when you are done.

**Before resetting or removing Ubuntu, back up your home directory outside xdesx and open the copy to verify it.** Both actions erase the Ubuntu system and home directory. Clearing the cached installer only removes the download. For an ordinary app upgrade, save your work and install the new APK over the old one. Leave Ubuntu installed.

Install only software you trust. Linux programs share a user account, display and clipboard. Some browser sandbox protections are disabled. Camera, microphone and storage grants can affect the whole session. [Security and privacy](docs/security.md)

## 5. Control a Mac in a window

**xdesx requires [High Performance Screen Sharing](https://support.apple.com/guide/remote-desktop/apdf8e09f5a9/mac).** The Mac needs Apple silicon and macOS Sonoma 14 or later. Standard screen sharing alone is insufficient. Apps run on the Mac. The phone displays the session and sends input over your local network. No receiver APK or Mac companion app is needed for this direction.

1. On the Mac, open **System Settings → General → Sharing**. Turn on **Screen Sharing**, open its details and allow your Mac account.
2. In xdesx, open **X → Mac → Screen Sharing**. Choose **Add a Mac**, enter a device name, the Mac's network address and account, and save.
3. Double-click the saved Mac or select it and press Enter. Sign in when prompted. Use a low-latency connection. If another High Performance session is active, end that session first.

## 6. Troubleshooting

| Symptom | Check first |
| --- | --- |
| The phone shows a touchpad and no desktop | With no monitor attached, select **More → Use desktop on phone**. |
| Android apps open but ignore input | Check **Connection & Permissions**, especially after a reboot. If using Shizuku, check that it is running. |
| A monitor stays blank | Test the phone desktop first. Verify video output, the cable and the monitor input. |
| The picture on a monitor has the wrong size | Open **More → Screen** and tap **External display has the wrong size**. |
| A window is larger than the desktop and its buttons are off screen | Hold **Alt** and drag anywhere in the window to bring the hidden part in. With the phone upright you can also switch to landscape for a wider desktop. |
| Windows or menus on the desktop look wrong | In **More → Screen**, tap **Windows or menus look wrong**. Your apps stay open, and the next desktop start uses the default again. |
| A browser cannot open the address | Check the switch in **More → Wireless display** and that both devices are on the same network or Tailscale. A router's guest network may keep devices apart. |
| The receiver is missing | Keep the receiver open. Check that the network allows devices to reach one another and try **Enter address**. |
| Mac login fails | Check the Mac model, macOS version, allowed account and existing High Performance sessions. |
| A Linux file dialog fails to open | See the [file chooser and graphics workarounds](COMPATIBILITY.md) before considering a reset. |

[Report a problem](https://github.com/n2ray/xdesx/issues/new/choose) with the phone model, Android and xdesx versions, display connection, affected app and steps to reproduce. Include the receiver or macOS version where relevant. Remove passwords, pairing codes, keys and private content from screenshots and logs.
