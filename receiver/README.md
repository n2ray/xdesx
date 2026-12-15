# XDesk Receiver

Use an Android phone, projector or TV box as a wireless display for xdesx. The phone streams video
and sound over the local network. A receiving tablet or phone can also send touch, mouse and keyboard
input back to the phone. See [PROTOCOL.md](PROTOCOL.md) for transport and compatibility details.

## Install

Download [xdesx-receiver.apk](https://github.com/n2ray/xdesx/releases/download/v1.0.1/xdesx-receiver.apk)
on the receiving device, or install it with `adb install -r xdesx-receiver.apk`. The app runs on
Android 5.0 (API 21) and later and appears in both phone and TV launchers.

## Use

1. Open XDesk Receiver. It shows its name and its address, and waits (the port is always 47140).
2. Open xdesx on the phone, on the same network, and choose this display. It is found over mDNS
   (`_xdesk-display._tcp`); across subnets, type the address shown on the receiver.
3. The first time, the receiver shows a 4-digit code: type it on the phone. After 3 wrong codes the attempt is refused
   and the next one gets a new code. Paired phones connect without a code from then on.

Options (long-press the idle screen, or press Menu / hold OK on a remote): rename the receiver, forget paired phones,
turn controlling the phone from this device on or off.
Back exits; leaving the app stops the receiver and tells the phone.

## Controlling the phone

On by default where there is a touch screen; turn it on in the options for a TV box with an air mouse. While it is on:

- It follows the app's input mode on the phone. In **Mouse & keyboard** mode, and on the Linux desktop, the screen
  is a touchpad for the phone's cursor, as the phone's own: move with one finger, tap to click, tap with two fingers
  to right-click, move two fingers to scroll, tap and then press to drag. In **Touch** mode every finger goes to the app
  where it is, so games and pinching work with several fingers. The handle's Like a computer / Like a tablet
  shows the mode now; over an Android app it is the same choice as the phone's button for that app, so switching
  either switches both.
- Tapping a text box opens the phone's own input method on the picture, Chinese and all, and the app moves the text
  box above it. Its keys are pressed where the finger is in both modes, so a held Delete repeats.
- A mouse points and clicks where it is on the picture, and its wheel scrolls. A keyboard types on the phone, Esc and
  shortcuts included.
- The blue handle on the right edge opens Keyboard (this device's input method), Like a computer or Like a tablet, Back,
  Home and Disconnect. Back on this device is Back on the phone; to leave, use Disconnect or go home.
- Text copied on either side can be pasted on the other, and files sent from the phone with *Send to computer or
  tablet* go to Downloads (on Android 9 and earlier, to this app's own Download folder).
- Disconnecting here, or leaving the app, ends the stream; the phone connects here only when you choose this
  receiver in XDesk, and a Mac plugged into the phone meanwhile does not take the stream over.

## What is supported

- H.264 (H.265 is offered when the device decodes it at the same size), decoded with low latency and shown as soon
  as each frame is ready, aspect ratio kept.
- The receiver asks for its screen size, scaled down to fit its decoder and at most 1920 on the long side, and tells
  the phone when the screen changes (rotation, HDMI mode).
- 16-bit PCM sound, kept within 150 ms of the picture.
- One phone at a time; another phone gets "busy".

The pairing token travels unencrypted: it keeps other phones on the network from casting by accident, it does not
protect against someone who can read the network.
