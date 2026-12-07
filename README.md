<div align="center">

# CrossMix OS Sleek

_A faster, flatter, Apple-style interface for CrossMix-OS on the TrimUI Smart Pro_

</div>

CrossMix OS Sleek is a fork of [CrossMix-OS](https://github.com/cizia64/CrossMix-OS) by Cizia. It keeps CrossMix's emulators, apps, configurations and PortMaster support, and replaces the stock TrimUI menu with a new native launcher.

> [!WARNING]
> **CrossMix OS Sleek is very experimental.** Back up your whole SD card before installing. It is provided as is, with no warranty of any kind (see the GPL-3.0 [license](LICENSE)). The authors are not responsible for data loss, corrupted saves or any damage to your device. Use it at your own risk.

<p align="center">
  <a href="_assets/readme/sleek/demo.mp4"><img src="_assets/readme/sleek/demo.gif" width="80%" alt="CrossMix OS Sleek launcher demo"></a>
  <br><sub>Launcher demo, rendered on a PC from the real launcher code. <a href="_assets/readme/sleek/demo.mp4">Full 60 fps video</a></sub>
</p>

<p align="center">
  <img src="_assets/readme/sleek/device.jpg" width="80%" alt="CrossMix OS Sleek on a TrimUI Smart Pro">
  <br><sub>Running on a TrimUI Smart Pro, tested on device.</sub>
</p>

<p align="center">
  <img src="_assets/readme/sleek/games.png" width="49%"> <img src="_assets/readme/sleek/game.png" width="49%">
  <img src="_assets/readme/sleek/settings.png" width="49%"> <img src="_assets/readme/sleek/display.png" width="49%">
  <img src="_assets/readme/sleek/apps.png" width="49%"> <img src="_assets/readme/sleek/terminal.png" width="49%">
</p>

## What Sleek changes

- **New launcher:** Games, Recents, Favorites, Apps and Settings tabs with animated focus, Inter type, Lucide icons and menu haptics. The left stick navigates like the D-pad.
- **Native settings:** Wi-Fi, Bluetooth, Display, Sound, Controls (stick dead zone and sensitivity), Language, Date & Time, Hotspot, SSH and About, all without the stock menu.
- **Native apps:** System Tools, Scraper, Boot Logo and a new Terminal with an on-screen keyboard.
- **Flat screens:** volume, brightness and battery pop-ups, the in-game Select+Start menu, a loading spinner with the game name, and plain shutdown and restart screens.
- **Port fixes:** Weston and Godot ports (such as Stacktris) start, PortMaster installs no longer crash, and shutting down during a game closes the game first.
- **Button fixes:** A/B prompts match the buttons, and the power button and brightness work at boot.
- **Slimmer card:** stock themes, icon packs, backgrounds, the Best collection and the CrossMix online updater are removed, about 350 MB in all.

## Device support

Sleek is built for the **TrimUI Smart Pro** (1280×720) on firmware 1.1.1. It has not been tested on the TrimUI Brick.

## Installing

1. Install [CrossMix-OS 1.3.0](https://github.com/cizia64/CrossMix-OS/releases) on your SD card and boot it once.
2. Download `CrossMix-OS-Sleek-<version>.zip` from this repository's [Releases](../../releases).
3. Unzip it to the root of the SD card and let it overwrite files. Your ROMs, saves, BIOS and settings are not in the package, so they stay as they are.
4. Boot the device. On the first boot, Sleek removes the stock themes, icon packs, backgrounds and Best collection it no longer uses.

Installing a stock CrossMix-OS update over Sleek replaces Sleek's files; install Sleek again afterwards.

## Getting the stock menu back

Delete `trimui/app/MainUI` from the SD card. The device then starts the stock TrimUI menu.

## Building

The launcher, Terminal and haptics daemon are in `_assets/sources/`. Each folder has a Makefile that cross-compiles for aarch64 with the TrimUI SDK.

## Credits

CrossMix-OS is by [Cizia](https://github.com/cizia64) and its contributors; everything below this section is CrossMix-OS's original documentation. Sleek uses [Inter](https://rsms.me/inter/) (SIL Open Font License) and [Lucide](https://lucide.dev) icons (ISC License). Like CrossMix-OS, Sleek is licensed under the GPL-3.0.

![bar](https://github.com/user-attachments/assets/730a4dd6-5f33-4274-9959-b188f3013142)

# Getting Started

First take a look to CrossMix Wiki, below are the different sections:

&nbsp;<br/>

## 🏠[Home](https://github.com/cizia64/CrossMix-OS/wiki/Home)

## 🛠️ [Installation](https://github.com/cizia64/CrossMix-OS/wiki/Installation)

## 🎮 [Emulators](https://github.com/cizia64/CrossMix-OS/wiki/Emulators)

## <img src="https://avatars.githubusercontent.com/u/96267164?s=200&v=4" width="20"> [PortMaster](https://github.com/cizia64/CrossMix-OS/wiki/PortMaster)

## :iphone: [Apps](https://github.com/cizia64/CrossMix-OS/wiki/apps)

## ⌨️ [Shortcuts](https://github.com/cizia64/CrossMix-OS/wiki/shortcuts)

## ❔ [FAQ](https://github.com/cizia64/CrossMix-OS/wiki/FAQ)

## 🔧 [Advanced Guides](https://github.com/cizia64/CrossMix-OS/wiki/Advanced-Guides)

## 🛈 [About](https://github.com/cizia64/CrossMix-OS/wiki/About)

## 🎁 [Contributing](https://github.com/cizia64/CrossMix-OS/wiki/Contributing)

&nbsp;<br/>&nbsp;<br/>

![bar](https://github.com/user-attachments/assets/730a4dd6-5f33-4274-9959-b188f3013142)

<p>&nbsp;</p>

# Some words from the author

I'm Cizia, a passionate retrogamer. I love the TrimUI Smart Pro, but I felt it deserved a more mature OS, better configured, and with more options. I worked tirelessly to create an image that meets my standards, and today, I'm sharing it with you.

There are some features I'm particularly proud of, such as:

- **Background and icon selectors**: it completes well the native theme selector.
- **Overlay selector**: Configure your default display ratio and overlay in one click for all platforms, plus new dedicated overlays.
- **SwanStation 16/9 mode launcher**.
- **Extensive work on emulator launchers and configuration**.
- **Default customization of the OS**: custom theme, icons and backgrounds, Polish language added and many new tools.
- **Firmware Update Wizard**: an automatic guide to help user to update if necessary.
- **Best packs standardization**: generic launcher, game shortcuts support and images on folders.

I would also like to extend a warm thank you to Kloptops for [PortMaster and his tools](https://github.com/kloptops/TRIMUI_EX) which are deeply used in CrossMix-OS.

Thanks to Schmurtzm for his numerous scripts, I have revised and integrated them into CrossMix-OS, which have greatly enhanced the available features:
- [PSX Analog Detector](https://github.com/schmurtzm/TrimUI-Smart-Pro/blob/main/SystemTools/Apps/SystemTools/Menu/EMULATORS/PSX%20Analog%20Detector.sh): Detects PSX games compatible with analog sticks and automatically sets the correct controller configuration.
- [BootLogo](https://github.com/schmurtzm/TrimUI-Smart-Pro/tree/main/Bootlogo): An app for easy boot logo flashing on TrimUI Smart Pro.
- [EmuCleaner](https://github.com/schmurtzm/TrimUI-Smart-Pro/tree/main/EmuCleaner): An app to display only emulators with ROMs installed.
- [System Tools](https://github.com/schmurtzm/TrimUI-Smart-Pro/tree/main/SystemTools): An app to centralize different apps/scripts in one place.
- [Resume at Boot](https://github.com/schmurtzm/TrimUI-Smart-Pro/tree/main/ResumeAtBoot): A set of scripts to add a resume game on startup feature.
- [Subfolder config override finder](https://github.com/libretro/RetroArch/issues/12021#issuecomment-2107300989) is also used in CrossMix-OS.
- [Scraper](https://github.com/schmurtzm/TrimUI-Smart-Pro/tree/main/Scraper): an app to automatically download boxarts.


I hope CrossMix-OS will become a reference among OSes based on the stock OS and continue to improve with community support.

&nbsp;<br/>&nbsp;<br/>

![bar](https://github.com/user-attachments/assets/730a4dd6-5f33-4274-9959-b188f3013142)

<p>&nbsp;</p>

## Help the CrossMix-OS project

I have more ideas and improvements for this project, and you might have some too. Don't hesitate to share them!

Contribute to this repo by making a Pull Request. If you have an improvement to propose and don't know how to use GitHub, send me a message!

Feel free to reach out to me to report bugs, request features, or just chat on **[Discord](https://discord.gg/Jd2azKX)** or on **[Github Issues](https://github.com/cizia64/CrossMix-OS/issues?q=is%3Aissue+is%3Aopen+sort%3Aupdated-desc)**

If you enjoy my work and want to support the countless hours/days invested, here are my sponsors:

- [![Patreon](_assets/readme/patreon.png)](https://patreon.com/Cizia)
- [![Buy Me a Coffee](_assets/readme/bmc.png)](https://www.buymeacoffee.com/cizia)
- [![ko-fi](_assets/readme/ko-fi.png)](https://ko-fi.com/H2H7YPH3H)


