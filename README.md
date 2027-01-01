<div align="center">

<img src="docs/images/banner.png" alt="REform" width="720">

# REform: Deformers on PC

**An unofficial native PC port of Deformers (Ready at Dawn, 2017), made from the PS4 version. Bring your own game.**

### Ported by _AhmaD_

[**Download**](https://github.com/zAhmaDz/REform/releases/latest) · [How to install](#install) · [Play with friends](#play-with-friends) · [Build from source](docs/BUILDING.md) · [Report a problem](https://github.com/zAhmaDz/REform/issues)

![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D4?style=flat-square)
![Vulkan](https://img.shields.io/badge/Vulkan-1.3-AC162C?style=flat-square)
![Licence](https://img.shields.io/badge/licence-GPL--2.0--or--later-blue?style=flat-square)

Discord: `xxahmad_gamesxx` · GitHub: [zAhmaDz](https://github.com/zAhmaDz) · Twitter: [@AhmadThambtha](https://x.com/AhmadThambtha)

</div>

> [!IMPORTANT]
> **The download has everything except the game.** No game files are included here or there. You need your own copy of Deformers for PS4 and its 1.05 update. This is a fan project and is not affiliated with Ready at Dawn or Sony.

| | |
|---|---|
| ![The start screen](docs/images/start.jpg) | ![A match in the desert](docs/images/desert.jpg) |
| ![A match between the circus tents](docs/images/tents.jpg) | ![Four players in split screen](docs/images/split-screen.jpg) |
| ![The launcher](docs/images/launcher.jpg) | ![Dressing up blobs in the launcher](docs/images/launcher-blobs.jpg) |

## What is this

Deformers is a physics brawler about squishy blobs that knock each other off an island. Its servers are gone. REform brings it to Windows with its own launcher, and online matches that one of the players hosts.

The game's original x86-64 code runs directly on your processor. The PS4 system around it is reimplemented, and its graphics are translated to Vulkan. That part is based on [shadPS4](https://github.com/shadps4-emu/shadPS4) and changed for this one game.

## Features

- **Launcher** with setup, graphics, controls, outfits and friends in one place
- **Any resolution up to 4K** and an unlocked frame rate
- **NVIDIA DLSS** upscaling on GeForce RTX cards
- **AMD FSR** upscaling and frame generation, on any graphics card
- **Mouse and keyboard** with keys you can change, and gamepads with Xbox button pictures
- **Split screen** for up to four players on one PC
- **Online with friends**, hosted by one of you: no server and no account
- **Double jump**, if you want it: an ON / OFF choice in the lobby of a match
- **Map creator**: build your own arenas and soccer fields with keyboard and mouse, and play them with friends
- **Every shape, hat, face and taunt unlocked**, with outfits for each split screen player

## Status

Playable from the menu to the end of a match. On the one PC it was made on (Ryzen 5 5600X, RTX 3070, Windows 11) a test match ran at about 150 fps on average in 2560x1440.

Not tested enough yet, so reports are very welcome:

- Online matches between two different homes. It works between PCs in the same home.
- AMD and Intel graphics cards, and other Windows versions
- A wide range of gamepads

Known problems:

- The first match can stutter, and parts of an island can be black for a second or two, while shaders are built. They are kept for the next time.
- Frame generation pauses in split screen.
- There is no Linux version.

## What you need

| | |
|---|---|
| System | Windows 10 or 11, 64 bit |
| Graphics | A card with Vulkan 1.3 and a current driver |
| Storage | About 7 GB for the game, on top of your packages |
| Game | Your own PS4 package of Deformers and its **1.05** update, both from the same region |

Packages that are still locked to a console can't be opened, and this project doesn't help with that.

## Install

1. Download `REform-windows-x64.zip` from the [latest release](https://github.com/zAhmaDz/REform/releases/latest) and unpack it into a new folder.
2. Start `DeformersLauncher.exe` and press **SET UP**.
3. Choose your game package and your update package. Unpacking takes a few minutes.
4. Pick your settings and press **PLAY**.

Windows may warn about an unknown publisher, because the program isn't signed. If you don't want to trust the download, [build it yourself](docs/BUILDING.md).

### Updates

When there is a new version, the launcher shows it on its first page. Press **Update now** and it downloads, checks and installs it, then starts again. Your game, settings and blobs stay as they are. You can turn the look for updates off on the **Game** page.

Versions 1.0 and 1.1 can't do this yet: unpack the newest zip over your old folder once.

[CHANGELOG.md](CHANGELOG.md) lists what is new in each version.

### Keys

| Key | Does | Key | Does |
|---|---|---|---|
| Mouse | look, menus | Left mouse | shoot |
| W A S D | move | Right mouse | charge |
| Space | jump, OK | Shift | grab |
| Q | power | Ctrl | shield |
| R | ready in the lobby | Esc | menu, back |
| F10 | frame rate | F11 | full screen |
| F12 | screenshot | | |

## Build your own maps

![A soccer field in the map creator](docs/images/map-creator.jpg)

Press **F6** in the main menu. Choose an arena and a mode and press **Build it**. With **Only the scenery** you start without the ground of the arena and build everything yourself.

| Key | Does |
|---|---|
| W A S D, Space, X | fly, up, down |
| Tab | list of objects, settings of the map |
| Left mouse | take the object you look at, place it |
| Right mouse | put it away |
| Wheel | turn |
| Shift + wheel, Z + wheel | tilt |
| Ctrl + wheel | higher, lower |
| F or middle mouse | place it in the air instead of on the ground |
| Alt + wheel | how far away it is in the air |
| C | copy |
| R | remove |
| B | unbreakable |
| G | grid |
| Ctrl + Z, Ctrl + Y | undo, redo |
| F5 | test the map, and back |

The list has whole arenas, single rocks and circus pieces, walls, abilities, decoration, starting places, and for **Form Ball** the goals of both teams and the ball. Under Tab you also choose whether abilities fall from the sky, whether there are disasters, and when broken objects return. A map can have 200 objects. Whole arenas are heavy, about eight of the largest fit on one map. For split screen, let the others join in the main menu first, then play the map.

Maps save by themselves, as small files in `user\maps`. Copy one there to use the map of a friend. To play one:

- **On one PC**: F6, then **Play** next to the map. It opens the usual lobby.
- **Online**: choose it under **Host a match** in the launcher. Your friends don't need the file, but everybody needs REform 1.3 or newer.

## Play with friends

Everybody needs REform and their own copy of the game.

1. Open **Friends** in the launcher and press **Go online**.
2. Send each other your full names, like `Blobby#1234`, and add them.
3. One of you presses **Host a match**. The others see it within about half a minute and press **Join**.
4. In the lobby, everybody presses **R** (X on a gamepad).

If a friend can't get in, the router of the host has to let **UDP port 47017** through. The launcher asks the router to do that, but not every router agrees. Let somebody else host, or use a free network app such as Tailscale, ZeroTier or Radmin VPN and **Join by address**.

> [!NOTE]
> The launcher finds friends through the public address book of BitTorrent (DHT). Nothing is downloaded or shared there, but whoever knows your full name can look up your home's internet address while you host. Only give it to friends.

## Reporting a problem

Turn on **Detailed log** on the Game page of the launcher, make it happen again, and [open an issue](https://github.com/zAhmaDz/REform/issues) with your graphics card, what you did, and the log from `user\log`. Please never attach game files.

## Where things are

| Folder | What it is |
|---|---|
| [`launcher`](launcher) | The launcher (C#, WPF): settings, friends, outfits, unpacking, updates |
| [`src/deformers`](src/deformers) | Everything made for this game: upscalers, frame generation, online, input, outfits |
| [`src`](src) | The PS4 runtime and the Vulkan renderer, from shadPS4 with changes |
| [`dlss_bridge`](dlss_bridge) | A small library of its own that talks to NVIDIA DLSS (MIT licence) |
| [`docs`](docs) | How to build, and pictures |
| `documents`, `externals`, `tests` | From shadPS4 |

The first commit is shadPS4 0.22.0 as it was. Everything after it is this port.

## Credits and licence

- **Deformers** was made by [Ready at Dawn](https://www.readyatdawn.com/). The game, its name and its art belong to their owners. The pictures above show the game running from an own copy.
- **[shadPS4](https://github.com/shadps4-emu/shadPS4)** and its contributors made the runtime this is built on. Problems with this port are not theirs, please don't report them there.
- **FidelityFX** by AMD (MIT licence).
- **NVIDIA DLSS**: the download has NVIDIA's unmodified `nvngx_dlss.dll` under NVIDIA's own licence, see `licenses/NVIDIA-DLSS.txt` in it. It is not under the GPL and is not part of this repository. NVIDIA, GeForce RTX and DLSS are trademarks of NVIDIA Corporation.
- The port was written with the help of AI: Claude, by Anthropic.

REform is free software under the [GPL-2.0-or-later](LICENSE), like shadPS4. Libraries keep their own licences, see [`LICENSES`](LICENSES).
