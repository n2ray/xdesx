# xdesx user manual

[简体中文](MANUAL.zh-CN.md) · [Website](https://xdesx.app/en/) · [Download for Android](https://github.com/n2ray/xdesx/releases/latest/download/xdesx.apk) · [Release notes](https://github.com/n2ray/xdesx/releases/latest)

**Start with just the phone.** Open two Android apps side by side. Install the built-in Ubuntu environment when you need Linux software. If you have a compatible Mac, bring its desktop into another window. You can try all three on the phone before deciding whether to connect a bigger screen.

The screenshots in this guide show xdesx 1.2.0 running on an Android emulator. Available apps and widgets depend on your device.

![xdesx 1.2.0 in landscape on an Android emulator with Android Files and an Ubuntu terminal side by side](docs/img/xdesx-desktop.png)

## 1. Install and activate

Use an ARM64 phone running Android 11 or later. Install **xdesx.apk** on it. No root is required. Install **xdesx-receiver.apk** only on a second Android device that will receive the desktop. A browser or Mac needs no receiver APK.

To send keyboard and pointer input to other Android apps, xdesx needs an input service. Choose one method.

- **Wireless debugging.** Connect to Wi-Fi. On the activation page, tap **Open wireless debugging settings**. In Android Developer options, turn on **Wireless debugging** and choose **Pair device with pairing code**. Keep the dialog open. Enter its **six digits** in the xdesx notification. If notification input is unavailable, open xdesx in split screen or a floating window. If asked for the port, use the number after the colon in that pairing dialog.
- **Shizuku.** If Shizuku is already running, select **Use Shizuku instead** and approve xdesx in Shizuku.

On HyperOS, enable **USB debugging (Security settings)** if prompted. After rebooting the phone, reopen xdesx and check **More → Connection & Permissions**. Reactivate the service if necessary. Repeat pairing if Android has forgotten the key.

If xdesx cannot find a wireless debugging connection port, it keeps your pairing. Switch to another Wi-Fi network and tap **Retry wireless activation**. If Shizuku is running, tap **Use Shizuku instead** to grant access. When Shizuku is already authorized and running, xdesx can use it directly.

**Upgrading to 1.3.4.** Save your work first. Install over the existing app to keep your data and Ubuntu environment. The current desktop session ends. Open xdesx once from the phone’s home screen afterwards. The input service normally switches to the new version without pairing again. If your Android receiver is older than 1.2.0, update it separately to sync scrolling preferences. The open platform is off by default. See section 6.

**Updates.** Open **More → Check for updates → Download and install** when an update is available. Confirm the Android prompt. The first time, allow xdesx to install apps. By default, xdesx checks at most once a day when opened and notifies you once per release. Turn off **Check once a day** on the same page to check manually.

## 2. Choose a screen

On the phone, tap **…** for **More**. Choose **Use desktop on phone** to see the desktop above the touchpad in portrait. Tap **Fn** to show the function keys.

| More | Phone desktop with Fn | Edit function keys |
| --- | --- | --- |
| ![More menu with Use desktop on phone](docs/img/xdesx-more.png) | ![Portrait desktop with the Fn row above the touchpad](docs/img/xdesx-phone.png) | ![Function key profile and available keys](docs/img/xdesx-keys.png) |

| Where you want the desktop | What to do |
| --- | --- |
| Phone | Open **More → Use desktop on phone**. Try the X menu at the top left. |
| Wired monitor | Use a phone with video output and a compatible USB-C cable or HDMI adapter. A charging cable alone may carry no video. Use the phone as a touchpad or attach a keyboard and mouse. |
| Wireless display | Install the [Android receiver](https://github.com/n2ray/xdesx/releases/latest/download/xdesx-receiver.apk) on the other device. Follow the pairing steps below. |
| A browser, such as on an iPad | Open **More → Wireless display** and turn on **Allow a browser to connect**. Then follow the [browser steps](#show-and-use-the-desktop-in-a-browser) below. |

On Android 17 and later, allow **Local network** when prompted for wireless display, discovery, Mac Screen Sharing or Ubuntu SSH over the LAN. You can still use the local desktop if you decline.

A wired monitor takes priority. Connecting one ends wireless display and moves the desktop to the monitor. Unplugging it does not restart wireless display. Use either a receiver or a browser at a time. When you disconnect, you can continue on the phone. **More → End Session** closes all desktop windows, so save your work first.

**Android Auto.** While safely parked, open xdesx in Android Auto. It requests full screen when opened or resumed. If the navigation bar stays visible, xdesx adjusts the desktop and touch area to the space reported by the car.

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

Click the arrow at the top center of the page to open the toolbar. Click it again or click the picture to close it. On a tablet or phone, tap **Keyboard** for the on-screen keyboard. On a computer, type directly with your keyboard. **Restore window** appears when a remote app is fullscreen and restores only that app. The separate fullscreen button controls the browser.

On an iPad, Safari works best. For real full screen in Chrome, add the page to the Home Screen and open it from its icon.

## 3. Open and manage windows

Open **X** at the top left and choose **Android → Files** or another installed app. Drag its title bar to move it. Click its icon in the top panel to switch back. Right-click a launcher entry to add it to **Favorites**, or a panel icon for window actions.

![Launcher with Android, Linux and Other devices tabs and the widgets and settings buttons at the bottom](docs/img/xdesx-launcher.png)

Use the gear **at the bottom of the X menu** for xdesx settings. The Settings app in the Android grid opens Android’s own settings.

To exit fullscreen without closing the app, tap **Exit Fullscreen** on the phone toolbar or press **Super+F11** on a keyboard connected to the phone. To close a native fullscreen app, use **More → Quit App**. See **More → Controls guide** for actions available in the current mode.

| Phone touchpad | Action |
| --- | --- |
| Slide or tap with one finger | Move the pointer or left-click |
| Swipe or tap with two fingers | Scroll or right-click |
| Move three fingers together | Drag a window or selection |
| Swipe left or right with four fingers | Switch apps |
| Swipe up with four fingers | Preview local windows, or open Mission Control on the Mac |
| Swipe down with four fingers | Show the local desktop, or the current Mac app's windows |

**Direct touch.** In landscape, tap the trackpad icon to switch between the touchpad and direct touch. A dot marks your finger while you touch the desktop. Move the mouse or use the touchpad to bring back the pointer. Drag a window edge or corner to resize it.

**Scrolling.** In **Settings → Mouse & Trackpad**, turn **Natural scrolling** off to swipe down with two fingers and see content farther down the page. Turn it on to move content with your fingers. This also applies to Mac sharing and syncs to the Android receiver. The mouse wheel keeps its direction. Mouse and trackpad speeds are adjustable separately.

**Typing.** Tap a text field first. If the keyboard stays hidden, tap **Keyboard** on the phone toolbar. Tap it again to hide it. You can also type with a Bluetooth or USB keyboard.

**Function keys.** Swipe the Fn row horizontally for more keys. In landscape, move the floating row by dragging its left handle. Under **More → Edit function keys**, tap to add or remove a key, or hold and drag to reorder keys or move them between groups. Use **+** to create a profile and the tabs to switch profiles.

### Widgets and wallpaper

1. Click the widgets icon next to the gear at the bottom of **X**, or right-click a blank area of the desktop and choose **Add widget**. Search or choose an app, then click **Add to desktop** on a preview. Complete any Android authorization or setup prompts on your phone.
2. Drag a widget to a free grid position. Widgets snap into place without overlapping. Use the mouse wheel or scroll with two fingers on the touchpad in lists such as calendars and mail. Open **Desktop widgets** to resize supported widgets, lock their positions or remove them. If a widget will not move, turn off **Lock widget position**.
3. Portrait and landscape on the phone have separate layouts. External displays keep their own layouts by display identity. Reconnect the original display to change or remove its widgets. Check the visible widgets before sharing a desktop. Other people may see messages or appointments.

![Desktop widgets grouped by app with a preview, Add to desktop and the position lock](docs/img/xdesx-widgets.png)

Under **Settings → Wallpaper**, let Refraction follow the system, select its light or dark version, or choose your own picture or a solid color.

## 4. Run Ubuntu software on the phone

1. Open **X → Settings** using the gear at the bottom. Choose **Ubuntu / Linux → Install Ubuntu**. Use Wi-Fi and leave space for the download, unpacked system and apps.
2. Open **X → Linux** and launch a terminal. To install a file manager, run these commands inside Ubuntu.

   ```sh
   sudo apt update
   sudo apt install thunar
   ```

3. Open Thunar from the Linux menu. If it is missing, choose **Ubuntu / Linux → System → Refresh Linux Applications** or run `thunar` in the terminal.
4. Copy text from an Android app and paste it into a Linux text editor. Some Qt applications need an additional input method such as fcitx5 for Chinese text.

![Installed Ubuntu environment with System, Files & storage, Graphics, Language & Time Zone and SSH tabs](docs/img/xdesx-ubuntu.png)

**Graphics.** Start with the default driver. On compatible hardware, run the render test under **Ubuntu / Linux → Graphics** before switching to the Qualcomm driver. Save your work and restart Ubuntu to apply the change. This closes Linux apps but keeps Android and Mac windows open.

### Files, backups and remote access

| Location | When to use it |
| --- | --- |
| `/home/xdesk` | Ubuntu's home directory. Keep Linux projects and settings here. The account name is `xdesk`. |
| `/mnt/xdesx` | Exchange files with Android. Save a file here in Ubuntu, then select **xdesx** in Android's system file picker. Copy important files outside the app before uninstalling. |
| `/mnt/phone` | Optional access to public phone storage. After granting access, restart Ubuntu and any running SSH service. Linux apps and SSH sessions can now change or delete these files. |

Under **Ubuntu / Linux → SSH**, add your other device’s OpenSSH **public** key, then enable remote login. By default, only the phone can connect. For another device on a trusted network, enable **Allow connections over LAN or VPN** and use the command shown for the phone’s network address. Keep the private key on the other device. Disable SSH when you are done.

**Before resetting or removing Ubuntu, back up your home directory outside xdesx and open the copy to verify it.** Both actions erase the Ubuntu system and home directory. Clearing the cached installer only removes the download. For an ordinary app upgrade, save your work and install the new APK over the old one. Leave Ubuntu installed.

Install only software you trust. Linux programs share a user account, display and clipboard. Some browser sandbox protections are disabled. Camera, microphone and storage grants can affect the whole session. [Security and privacy](docs/security.md)

## 5. Control a Mac in a window

**xdesx requires [High Performance Screen Sharing](https://support.apple.com/guide/remote-desktop/apdf8e09f5a9/mac).** The Mac needs Apple silicon and macOS Sonoma 14 or later. Standard screen sharing alone is insufficient. Apps run on the Mac. The phone displays the session and sends input over your local network. No receiver APK or Mac companion app is needed for this direction.

1. On the Mac, open **System Settings → General → Sharing**. Turn on **Screen Sharing**, open its details and allow your Mac account.
2. Open **X → Other devices → Mac Screen Sharing**. Choose **Add a Mac**, enter a device name, the Mac’s network address and account, and save.
3. Click **Connect** beside the saved Mac and sign in when prompted. Use a low-latency network. If another High Performance session is active, end it first.

**Optional low-latency mode.** On the phone, open **More → Display & recovery** and scroll down to **Mac screen sharing experiments**. Turn on **Adaptive audio and low-latency input**, then disconnect and reconnect to the Mac. This mode prioritizes input and is off by default. If audio breaks up or lags, turn it off and reconnect. The two 120 Hz requests are independent. The Mac may still send only 60 fps.

![Mac Screen Sharing setup instructions and Add a Mac button before connecting](docs/img/xdesx-mac.png)

## 6. Let an agent work Android apps

The **open platform** lets an AI agent or a script in Ubuntu work the Android apps you choose. The app runs on a hidden, muted screen while you go on using the phone, the desktop on the phone or an external display. Accounts you are signed in to in the app are ready to use.

**What you need.** Android 14 or later, the built-in Ubuntu, and xdesx activated through **wireless debugging**. It does not work yet with Shizuku alone. Bring your own agent: install it in the built-in Ubuntu, or run it on another computer that logs in to the built-in Ubuntu over SSH.

1. On the phone, open **More → Open platform** and turn on **Enable open platform**. It is connected once the status says **Ready**.
2. Tap **Allowed apps** and add the apps an agent may work. While the list is empty, an agent can work no Android app.
3. Run all `xdesx` commands as the Ubuntu desktop user, `xdesk`. Over SSH, check with `id -un`. If it prints `root`, switch users with `su - xdesk`. Then run `xdesx status`. An answer like `{"apps":1}` means it works. The number counts the allowed apps.
4. Give your agent the [xdesx skill](skills/xdesx/SKILL.md), once. Tell it “Install the xdesx skill from https://github.com/n2ray/xdesx”, or run this command on the system the agent runs on (needs Node.js 22.20 or later):

   ```bash
   npx skills add n2ray/xdesx -g
   ```

5. Start a new session and tell the agent what to do. For example: “Use xdesx to open the calculator and work out 17×23.”

Without installing, or offline, have the agent read `/usr/local/share/xdesx/SKILL.md` in the built-in Ubuntu first. That file is updated with the app and always matches the xdesx on the phone.

A notification on the phone shows when an agent is working. Tap **Stop working** there or in **More → Open platform** to end it at once. If you open the app yourself, the agent steps back and you get the app and its sound.

**Taking over.** An agent can move the app as it is into a window on the xdesx desktop, or open a finished Linux file there. Start the xdesx desktop first. If a file is ready while you are using the desktop, xdesx sends a notification and opens the file only when you tap it.

You can also use the command yourself.

```sh
xdesx apps calculator                   # find an allowed app
xdesx open com.example.app              # open it, returns a session and the page
xdesx click SESSION 12                  # tap control 12
xdesx show SESSION                      # move it to the desktop for you
xdesx close SESSION                     # end the session and close the app

xdesx open com.example.app --file report.pdf   # share a Linux file into the app, in a new session
```

`xdesx --help` lists all commands.

**Current limits**

- One app at a time. A dual app is listed and allowed on its own, but cannot be given Linux files directly. Apps that share the system's identity, such as Android Settings, cannot be muted on their own and are not supported.
- An agent can tap, long-press, type, scroll lists and drag along a path, for sliders and maps. Gestures with several fingers, such as pinch to zoom, are not supported. Games that need quick reactions are not a good fit.
- An app that you are using or that is playing sound is left alone.
- On some phones the app pauses when the screen goes off. The agent is told, and can go on when the screen is back on.
- Sign-ins, verification codes and system permission dialogs are for you to handle.

Turning the switch off stops work in progress and keeps the list. Read [the open platform's security notes](docs/security.md#the-open-platform) before you turn it on.

## 7. Troubleshooting

| Symptom | Check first |
| --- | --- |
| The phone shows a touchpad and no desktop | With no monitor attached, select **More → Use desktop on phone**. |
| Android apps open but ignore input | Check **Connection & Permissions**, especially after a reboot. If using Shizuku, check that it is running. |
| A monitor stays blank | Test the phone desktop first. Verify video output, the cable and the monitor input. |
| The on-screen keyboard stays hidden | Tap the text field, then tap **Keyboard** on the phone toolbar. |
| Sound comes from the wrong device | Check **More → Audio output** on the phone. |
| The picture on a monitor has the wrong size | Open **More → Display & recovery** and tap **External display has the wrong size**. |
| A window is larger than the desktop and its buttons are off screen | Try **Alt + left-drag** to move the window. If the title bar is off screen, use **Settings → Desktop & Windows → Bring Windows Back on Screen**. For a wider desktop, rotate to landscape. |
| Windows or menus on the desktop look wrong | In **More → Display & recovery**, tap **Windows or menus look wrong**. Your apps stay open. The next desktop start uses the default again. |
| A browser cannot open the address | Check the switch in **More → Wireless display** and that both devices are on the same network or Tailscale. A router's guest network may keep devices apart. |
| The receiver is missing | Keep the receiver open. Check that the network allows devices to reach one another and try **Enter address**. |
| Mac login fails | Check the Mac model, macOS version, allowed account and existing High Performance sessions. |
| The open platform stays on **Connecting** | Check that the built-in Ubuntu is installed, and check the wireless debugging service under **More → Connection & Permissions**. It cannot connect with Shizuku alone. |
| `ANDROID_OFFLINE` | Check `id -un`. If it prints `root`, try `su - xdesk -c 'xdesx status'`. If `xdesk` also reports offline, open xdesx, check wireless debugging and look for **Ready** under **More → Open platform**. |
| `PLATFORM_OFF` | The open platform is disabled. To use it, turn it on under **More → Open platform**. |
| An app has no sound after a session | Turn the switch in **More → Open platform** off and on again and wait for **Ready**. When xdesx connects, it undoes a mute that was left behind. |
| A Linux file dialog fails to open | See the [file chooser and graphics workarounds](COMPATIBILITY.md) before considering a reset. |

[Report a problem](https://github.com/n2ray/xdesx/issues/new/choose) with the phone model, Android and xdesx versions, display connection, affected app and steps to reproduce. Include the receiver or macOS version where relevant. Remove passwords, pairing codes, keys and private content from screenshots and logs.
