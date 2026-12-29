<h1 align="center">Super Mario Sunshine for PlayStation 3</h1>

<p align="center">
  Isle Delfino on your PS3, alone or with up to eight players online
</p>

<p align="center">
  <a href="https://discord.gg/RJD3N5F3x9"><b>Join our Discord</b></a> for help, news and feedback
</p>

This is [sms-pc-port](https://github.com/chasem-dev/sms-pc-port), the PC version of Super Mario Sunshine built on its decompilation, running natively on the PlayStation 3.

## Features

- **The whole game, natively.** Not an emulator: the game itself, compiled for the PS3.
- **30 or 60 FPS.** The game aims for 30 on a PS3, with a 60 FPS option.
- **Online co-op.** Host a game for up to eight players and share an invite code. Everyone plays in the same world, on the host's save.
- **Super Mario Eclipse, built in.** Add a disc image of the big fan-made adventure next to Sunshine's and choose which one to play each time you start.
- **HD.** 720p output, anti-aliasing, FXAA, texture filtering and widescreen.
- **HD texture packs.** The game converts them to the PS3's own texture format as you play, and keeps the result.
- **Copy files from USB.** Your disc image and texture packs are found on a USB drive. No file manager or FTP needed.
- **Made for the controller.** Rumble, FLUDD's pressure on the analog triggers, and every setting in the pause menu.

## What you need

- A PlayStation 3 that can run homebrew, or [ARMSX3](https://github.com/ARMSX2/ARMSX3) on Android.
- Your own disc image of Super Mario Sunshine, **US version (GMSE01)**, as `.iso`, `.gcm` or `.ciso`. **The game is not included, and we can't help you find it.** If yours is an `.rvz`, convert it to ISO with [Dolphin](https://dolphin-emu.org) first (right-click the game, Convert File).
- About 1.5 GB of free space on the console.

## Installation

1. Install `sunshine.pkg` like any other package.
2. Copy your disc image to a USB drive formatted as **FAT32** (a PS3 can't read NTFS or exFAT drives by itself), either directly on it or in a folder named `sunshine`. The file name doesn't matter.
3. Plug the drive in and start the game. It finds the image and copies it to the console, so you only need the drive once.

You can also copy the image yourself to `dev_hdd0/game/SMSPS3001/USRDIR/`.

## Super Mario Eclipse

[Super Mario Eclipse](https://gamebanana.com/mods/536309) is a fan-made adventure with new places, moves and Shines. Its code is part of this port, and its levels come from your own disc image. This is optional: without one, the port is simply Super Mario Sunshine.

1. Make the Super Mario Eclipse **1.1.0** disc image by applying the patch from that page to your own Super Mario Sunshine image, US version.
2. Put it on the USB drive in the same way as Sunshine's. The file name doesn't matter, and it takes another 1.5 GB on the console.
3. Start the game and choose which one to play. With both images on the console, it asks each time.

- The world starts out dark and gets brighter as you find Shines. If you prefer it bright, set **Darkness** to **Vanilla** in Eclipse's settings, on its file select screen.
- Its saves are kept apart from Sunshine's.
- Eclipse is for one player, so online play is for Sunshine.

## Playing online

Pause the game, press Triangle for the settings and open **Online**.

- **To host,** load your save, choose **Host Game** and give your friends the **Invite Code**. Friends in the same home use the **Same Network Code** instead.
- **To join,** choose **Join Game** and type the code. You play in the host's world, and your own saves stay as they are.
- The game asks your router to let friends in. If there is no invite code, forward UDP port 24002 to your console.
- An invite code contains your internet address, so only give it to people you know.

The codes are the same kind the PC version uses. Playing together with PC is new, so please report anything odd.

## HD textures

1. Get a pack made for the US version, such as [Super Mario Sunshine UHD](https://github.com/qashto/Super_Mario_Sunshine_UHD_Texture_Pack). The 1080p download, `GMS_1080.zip`, suits the PS3 best.
2. Put the zip, as it is, in a folder named `sunshine` on a USB drive.
3. Start the game with the drive plugged in and choose **Yes** when it asks.

The first visit to each area takes longer while its textures are converted. You can turn them off in the graphics settings.

## Languages

The game is in English. German, French, Spanish, Italian, Polish and Brazilian Portuguese come as language packs made by the sms-pc-port project:

1. Download the pack for your language, such as `sms-language-fr-1.3.0.zip` for French, from [its releases page](https://github.com/chasem-dev/sms-hd-texture-extras/releases/tag/languages-v1.3.0).
2. Put the zip, as it is, in a folder named `sunshine` on a USB drive.
3. Start the game with the drive plugged in and choose **Yes** when it asks.

No USB drive at hand? Copy the zip over FTP to `dev_hdd0/game/SMSPS3001/USRDIR/languages/` instead, and start the game.

You can switch languages under **Settings > Gameplay > Language**. The change takes effect the next time you start the game.

## Controls

| Button | Action |
| --- | --- |
| Left stick | Move |
| Right stick | Camera |
| Cross | Jump (A) |
| Circle | Dive, grab, talk (B) |
| Square | Switch FLUDD's nozzle (X) |
| Triangle | Look around (Y) |
| R2 | Spray standing still, and aim with the left stick (R). Press lightly to spray while running |
| L1 | Spray while running |
| L2 | Center the camera, ground pound in the air (L) |
| R1 | Map (Z) |
| Start | Pause |
| Triangle, while paused | Settings |

You can change what each button does under **Settings > Controls**. **Move With** is there too: it moves Mario with the D-pad instead of the left stick. **Stick Sensitivity** makes small pushes of the sticks do less. The menus follow along: the button for Jump also confirms.

## Good to know

- Your saves are in `dev_hdd0/game/SMSPS3001/USRDIR/save/`. Copy that folder to back them up.
- If the picture gets less smooth, turn off HD resolution and anti-aliasing, or set the frame rate to 30.
- If something goes wrong, please open an issue and say what you were doing and what you were playing on. `USRDIR/log.txt` helps a lot. It can contain the names of players you met online.

## Building

Every push is built by GitHub Actions, and the finished package is attached to the run. The [workflow](.github/workflows/build.yml) is also the best guide to building it yourself. It gets the original sources, applies this port's changes and compiles everything with [PSL1GHT](https://github.com/ps3dev/PSL1GHT). No disc image is needed to build, and nothing from the disc is ever part of the package.

| Folder | What's in it |
| --- | --- |
| `ps3/src` | The renderer, sound, controller, online menu, texture converter and USB import |
| `ps3/compat` | What the PS3 lacks for the original code |
| `tools` | The scripts that prepare and patch the original sources |
| `ps3/tests` | Tests that run on a PC |

## Credits

This port exists because of the people whose work it's built on:

- **[sms-pc-port](https://github.com/chasem-dev/sms-pc-port)** by chasem-dev and contributors: the PC version and its online play. If you enjoy this, thank them first.
- **[Super Mario Eclipse](https://github.com/JoshuaMKW/Super-Mario-Eclipse)** by JoshuaMK and the Eclipse team, with Better Sunshine Engine and Better Sunshine Moveset.
- **[The Super Mario Sunshine decompilation](https://github.com/doldecomp/sms)** by the doldecomp contributors.
- **[PSL1GHT and ps3toolchain](https://github.com/ps3dev)** by the PS3 homebrew community.
- **[Inter](https://rsms.me/inter)** by Rasmus Andersson and contributors: the font of the names online.

PS3 port by [jpolo1224](https://github.com/jpolo1224).

## Licenses

The code of this port is licensed under [MIT](LICENSE), the same license as sms-pc-port. Every other project keeps its own license, listed in [THIRD_PARTY.md](THIRD_PARTY.md). Because it contains Super Mario Eclipse's code, the finished package is under the [GPL, version 3](COPYING.GPL-3.0).

This is a free fan project. It is not affiliated with or endorsed by Nintendo or Sony.
