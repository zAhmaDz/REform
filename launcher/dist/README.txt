REform - PC port of Deformers (unofficial), by _AhmaD_

  Discord   xxahmad_gamesxx
  GitHub    https://github.com/zAhmaDz
  Twitter   https://x.com/AhmadThambtha

Start DeformersLauncher.exe, choose your settings and press PLAY.

FIRST START
  If the "game" folder is empty, the launcher shows SET UP. Choose your own
  copy of the game: the PS4 package and its 1.05 update package. Unpacking
  takes about two minutes and 7 GB.

UPDATES
  The launcher tells you when there is a new version. Press "Update now", the
  rest happens by itself. Your "game" and "user" folders are not touched.
  To stop it from asking GitHub, turn off "Look for updates" on the Game page.

KEYS
  Mouse         look, menus               Left mouse    shoot
  WASD          move                      Right mouse   charge
  Space         jump, OK                  Shift         grab
  Q             power                     Ctrl          shield
  R             ready in the lobby        Esc           menu, back
  F10           frame rate                F11           full screen
  F12           screenshot (user\screenshots)

  Keys can be changed in the game, under Options. Gamepads work without
  setup. More players join in the main menu with the Menu button of their
  gamepad.

MAP CREATOR
  Press F6 in the main menu of the game to build your own arenas and soccer
  fields. The keys are at the bottom of the screen while you build, Tab opens
  the list of objects, F5 tests the map. Maps are saved in user\maps.
  To play one with friends, choose it next to "Host a match" in the launcher.
  Everybody needs version 1.3 or newer.

PLAYING WITH FRIENDS
  Everybody needs this port with their own copy of the game.
  1. Open Friends in the launcher and press "Go online".
  2. Send each other your full names, like Blobby#1234, and add them.
  3. One of you presses "Host a match". The others see it within about half
     a minute and press "Join". The host keeps the launcher open.
  4. In the lobby, everybody presses R (X on a gamepad) to be ready.

  Several of you on one PC: set "Players on this PC" on the Friends page. The
  others press the Menu button of their gamepad in the main menu, and the
  lobby opens when all of them are in.

  Joined too early? Press Esc on the message, the game tries again by itself.

  While you host, whoever knows your full name can look up the internet
  address of your home. Only give the name to friends.

  If a friend doesn't get in: the router of the host has to let UDP port
  47017 through. The launcher asks it to (UPnP), but some routers and many
  mobile or shared connections don't allow it. Then either let somebody else
  host, or install the same free network app on both PCs (Tailscale, ZeroTier
  or Radmin VPN) and use "Join by address" with the host's address from it.

IF SOMETHING IS WRONG
  Turn on "Detailed log" in the launcher and look in user\log.
  Deleting the folder user\cache makes the game build its shaders again.
  Your settings and outfits are in the "user" folder.
  Overlays of MSI Afterburner / RivaTuner don't show while DLSS is on.

ABOUT
  The game is by Ready at Dawn. This port has no game files; it runs your own
  copy. It is based on shadPS4 (GPL-2.0-or-later) with changes made for this
  game. The source code is at https://github.com/zAhmaDz/REform and the
  licences are in the "licenses" folder.

  NVIDIA DLSS (nvngx_dlss.dll) belongs to NVIDIA and is under its own licence,
  licenses\NVIDIA-DLSS.txt. NVIDIA, GeForce RTX and DLSS are trademarks of
  NVIDIA Corporation. FidelityFX (amd_fidelityfx_vk.dll) is by AMD.

  You can share this port, but not the "game" and "user" folders.
