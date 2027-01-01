# Changelog

All versions are on the [releases page](https://github.com/zAhmaDz/REform/releases).

## 1.4 (2027-01-01)

**New**

- Double jump. Turn it on or off in the lobby of a match, above the name of the map: with it, everybody can jump once more in the air, after every jump from the ground. The one who opens the lobby decides, also online, and the choice is remembered. It takes the place of the voice chat choice, which did nothing in REform.

## 1.3.2 (2026-12-31)

**Fixed**

- Map creator: "Leave game" in the menu of the game, while testing a map with F5, led to a black screen, and leaving from there crashed. It now saves the map and goes to the main menu, like "Save and leave".

## 1.3.1 (2026-12-31)

**Fixed**

- Own maps with "Only the scenery": the original ground came back when the map was played, alone and online. The game places it a second time while it loads, and the players' side has one of its own. Now the map is built when everybody has loaded, and looks the same as in the map creator.
- Online, a guest could crash after a match on such a map.

## 1.3 (2026-12-31)

**New**

- Map creator. Press F6 in the main menu, choose an arena and a mode, and fly around in it with keyboard and mouse. Place whole arenas, rocks, walls, circus pieces, cacti, abilities, decoration, starting places, goals and the ball. Turn and tilt them, put them on the ground or in the air, make them unbreakable, take the original ground away. [How it works](README.md#build-your-own-maps)
- Own soccer fields for Form Ball: goals of both teams, the ball and the players wherever you put them.
- Test the map while you build it with F5, play it in a normal lobby, or choose it under "Host a match" to play it online. Everybody needs version 1.3 for that.

**Changed**

- Joining a friend who is already playing: the game tries again by itself until there is a place, instead of stopping at "lobby is full".
- Friends who do nothing for a minute are no longer thrown out of a match.

**Fixed**

- The game could stay black when it starts. Its threads could all go to sleep in the moment the first file arrives, and none of them looked at it again.
- The memory for the physics is three times as large. A host needs it twice, for the server and for the players, and it could run out.
- A guest tries again after every kind of failed connection, not only after a refusal.

## 1.2.1 (2026-12-31)

**Fixed**

- The menu and the blob disappeared in the workshop, and nothing worked anymore. Everything unlocked also showed two forms that were never finished, a werewolf and a dragon. The game has no files for them, and its scripts stopped when one was selected. They are no longer on the list.

**Changed**

- Three players in split screen: the view of the third player is as wide as the screen, without black areas next to it.

## 1.2 (2026-12-31)

**New**

- The launcher finds new versions and installs them with one button. The game, settings and progress stay as they are. The look for updates can be turned off on the Game page.

**Changed**

- Two players in split screen use the full width of the screen. The original game leaves black areas next to both views.
- The workshop has no shop tab anymore. Everything is unlocked, and the servers of the shop are gone.

**Fixed**

- The workshop could get stuck in a window of the shop: it waited for the servers and then ignored the mouse.
- A crash while the port looked for the picture with the menu logo. It read memory that isn't always there, and the picture stood still.

## 1.1 (2026-12-30)

- NVIDIA DLSS upscaling is part of the download.
- The runtime files of Microsoft C++ are part of the download, so there is nothing else to install.

## 1.0 (2026-12-30)

The first release:

- Launcher for setup, graphics, controls, outfits and friends
- Up to 4K, unlocked frame rate, AMD FSR upscaling and frame generation
- Mouse and keyboard, and gamepads
- Split screen for up to four, and online matches hosted by one of the players
- Every shape, hat, face and taunt unlocked
