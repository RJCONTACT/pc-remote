# PC Remote

Use an Android phone as a point-and-click remote for a Windows PC or a Mac, from across the room.

A personal side project by Rishik Jha, designed and built with AI (Claude).

## Download

Latest version: **1.6** (early version)

- **Phone:** [PC-Remote-Android.apk](https://github.com/RJCONTACT/pc-remote/releases/download/v1.6/PC-Remote-Android.apk)
- **Windows:** [PC-Remote-Windows.exe](https://github.com/RJCONTACT/pc-remote/releases/download/v1.6/PC-Remote-Windows.exe)
- **Mac:** [PC-Remote-Mac.dmg](https://github.com/RJCONTACT/pc-remote/releases/download/v1.6/PC-Remote-Mac.dmg) (macOS 13 or later, Apple silicon and Intel)

You need the phone app, plus the one for your computer. [All versions and release notes](https://github.com/RJCONTACT/pc-remote/releases/)

## What it does

- **Point:** aim the phone and the cursor follows, across one or more monitors
- **D-pad:** arrows, OK, back, Start menu (Apps on a Mac), open windows (Mission Control on a Mac)
- **Mouse buttons:** left, middle and right click
- **Touchpad:** slide, tap, drag, two-finger scroll
- **Keyboard:** click a text box on the computer and the phone's keyboard opens; what you type appears there
- **Media and power:** volume, mute, play or pause, lock, sleep
- **Your layout:** in **Settings → Main controls**, choose **Bottom** to move the round control within thumb reach, or keep it at the **Top**
- **Games (Windows):** a drawer with the games installed on the PC. Tap one to open it, or close the one being played
- **Controller (Windows):** when a game starts, slide to turn the phone into an Xbox or PS5 style controller. The triggers press harder the further you slide down them, and the phone rumbles with the game. Use the default layout, or move and resize the buttons yourself

## Design

The phone app and the Windows app follow [Fluent 2](https://fluent2.microsoft.design/), Microsoft's design system for Windows. The phone app also has a Mac theme: glass in the spirit of Apple's Liquid Glass, with colours from Apple's [Human Interface Guidelines](https://developer.apple.com/design/human-interface-guidelines/color). There's an Android theme too, with colours, shapes and motion from Google's [Material 3](https://m3.material.io/). Pick one in **Settings → Theme**; until you do, it matches your computer. The Mac app is built from Apple's own controls.

- **Windows colours, corners and motion** come from Microsoft's published values. The Windows app follows light and dark mode.
- **The Windows look is solid,** with no glass or blur.
- **Icons** are Microsoft's [Fluent System Icons](https://github.com/microsoft/fluentui-system-icons) (MIT licence), in every theme.

## How it works

- `phone/` is the Android app (Android 8 or later). The motion sensor and network code are Java; the screen is one HTML file, `phone/assets/remote.html`.
- `pc/pcremote.c` is the Windows app. It sits by the clock and turns messages from the phone into mouse and keyboard input.
- `mac/PCRemote.swift` is the Mac app. It does the same job from the menu bar and speaks the same messages.
- They find each other on the home network and pair with an 8-character code. Messages after that are encrypted. The app doesn't save or log what you type, and doesn't use a server.

## Build

On Ubuntu 24.04:

```sh
sudo apt install aapt apksigner zipalign dalvik-exchange android-sdk-platform-23 gcc-mingw-w64-x86-64 openjdk-21-jdk
sh build.sh
```

For the Mac app, run `bash mac/build.sh` on a Mac with Xcode's command line tools. GitHub also builds and tests it on every change (`.github/workflows/mac.yml`).

The Ubuntu build writes `dist/PC Remote.exe` and `dist/PC-Remote.apk`. The first build makes a new `signing.p12` with a simple default password. It is for personal installs only: keep it out of Git, and use your own key and password if you share the app.

## Use

1. Open PC Remote on the computer.
   - **Windows:** if Windows Firewall asks, allow access.
   - **Mac:** drag PC Remote to Applications and open it. macOS blocks it the first time because it isn't registered with Apple: go to **System Settings → Privacy & Security** and choose **Open Anyway**. Then turn on PC Remote under **Privacy & Security → Accessibility**, so it can move the pointer. After each update, remove it from that list and add it again.
2. Install the APK on the phone. Both must be on the same router.
3. Pick your computer in the app and type the code shown on it.
4. In Point mode, aim the phone and the cursor follows. If it's off, open **Settings** and choose **Calibrate the pointer**: hold the button, aim at the pointer, then let go.

### Using the phone as a controller

For games to see a real controller, the PC needs the free [ViGEmBus driver](https://github.com/nefarius/ViGEmBus/releases/latest), installed once. The phone app offers the download page the first time. It's made by Nefarius, not by this project, and no longer gets updates; some online games may not allow it.

- **With the driver,** games see an Xbox 360 or PlayStation 4 controller. The driver has no PS5 one, so the PS5 layout shows up as a PS4 controller.
- **Triggers:** tap or hold for a full press. Slide up or down to control the strength, for example the throttle in a racing game.
- **Rumble:** the phone vibrates when the game shakes the controller. To save battery, turn off **Rumble from games** in the controller's settings.
- **Without it,** there's no rumble, the triggers are only on or off, the buttons press keyboard keys (WASD, Space, E and so on) and the right stick moves the mouse.

## Limits

- Games are found from Steam, Epic, Ubisoft Connect, GOG and Windows' own list of games. Others may not appear.

- It can't unlock or wake the computer. On Windows it also can't answer administrator prompts or control apps running as administrator.
- The pointer can drift. **Calibrate the pointer** in Settings lines it up again.
- Anyone with the pairing code on the same network can control the computer. Press **New code** to remove access.
- Neither computer app has a paid certificate, so Windows and macOS warn before opening it.
- The Mac app is new. It passes its tests on GitHub's Apple silicon and Intel Macs, but hasn't been used with a real phone yet.
