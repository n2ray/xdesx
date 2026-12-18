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

## 2. Choose a screen

| Where you want the desktop | What to do |
| --- | --- |
| Phone | Open **More → Use desktop on phone**. Try the X menu at the top left. |
| Wired monitor | Use a phone with video output and a compatible USB-C cable or HDMI adapter. A charging cable alone may carry no video. Use the phone as a touchpad or attach a keyboard and mouse. |
| Wireless display | Install the [Android receiver](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) on the other device. Follow the pairing steps below. |
| A browser, such as on an iPad | Turn on the switch in **More → Show in a browser** and open one of the addresses it lists, on the same network or your Tailscale. The desktop takes the shape of the browser's window, up to 2560 pixels wide or high. The phone still works the desktop. There is no code: anyone who can reach the address sees the desktop, so turn it off when you are done. |

Wired and wireless displays show the **same external desktop**. The wireless receiver streams its picture and sound. Unplug the monitor or stop casting to continue on the phone. **More → End Session** closes all desktop windows, so save your work before using it.

### Pair a wireless display

1. Open **XDesk Receiver** on an Android projector, TV box, tablet or second phone. That is the receiver's launcher name. Put both devices on the same trusted network.
2. On the sending phone, choose **More → Cast to receiver**. Select the receiver or choose **Enter address** and type the address displayed on it.
3. Enter the **four digits on the receiver** on the phone. The six-digit code from Android settings is only for initial activation.
4. To disconnect, return to **Cast to receiver** and select the stop action, or exit the receiver. To remove an old pairing, open the receiver's options. [Receiver instructions](receiver/README.md)

## 3. Open and manage windows

Open the **X** menu. Choose **Android** and launch Calculator, then open a second app. Drag a title bar to move a window. Select its button in the top panel to switch back. Right-click a launcher entry to add it to **Favorites**. Right-click a task in the panel for window actions.

For an Android app in native fullscreen, **Exit Fullscreen** brings the app back into a window and keeps it running. The close action ends that app. Use **More → Toolbar help** for the controls available in the current mode.

| Phone touchpad | Action |
| --- | --- |
| Move three fingers together | Drag a window or selection |
| Swipe left or right with four fingers | Switch apps |
| Swipe up with four fingers | Preview local windows, or open Mission Control on the Mac |
| Swipe down with four fingers | Show the local desktop, or the current Mac app's windows |

Use **Keyboard** for the phone input method. Customize the function key strip under **More**, where you can also keep several named sets of keys and tap a tab to switch. If audio is playing on the wrong device, check **More → Audio output**.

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
| A monitor stays blank | Test the phone desktop first. Verify video output, the cable and the monitor input. After a display mode change, try **More → Restore Native Display**. |
| The receiver is missing | Keep the receiver open. Check that the network allows devices to reach one another and try **Enter address**. |
| Mac login fails | Check the Mac model, macOS version, allowed account and existing High Performance sessions. |
| A Linux file dialog fails to open | See the [file chooser and graphics workarounds](COMPATIBILITY.md) before considering a reset. |

[Report a problem](https://github.com/n2ray/xdesx/issues/new/choose) with the phone model, Android and xdesx versions, display connection, affected app and steps to reproduce. Include the receiver or macOS version where relevant. Remove passwords, pairing codes, keys and private content from screenshots and logs.
