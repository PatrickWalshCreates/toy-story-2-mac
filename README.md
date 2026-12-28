# Buzz Lightyear to the Rescue for Apple Silicon

Plays *Toy Story 2: Buzz Lightyear to the Rescue* (1999, PC) natively on Apple Silicon Macs. The launcher translates the
game's own program from your disc image into a program for your computer, on your computer. No emulator, and no game files in
this project.

**[Website and download](https://patrickwalshcreates.github.io/toy-story-2-mac/)**

**Modern Windows version: coming soon.** The version for 64-bit Windows 10 and 11 is in this source and has run under Wine. It is released once it has
been tested on a real PC.

- 60 pictures a second, drawn at 2560 × 1440, up to 3840 × 2160
- Widescreen that shows more of the world at the sides (16:10, 16:9, 21:9), or the original 4:3
- Full draw distance: characters, coins and scenery no longer pop in and out. F1 > Graphics > Draw Distance goes back to the original
- Keyboard and gamepad, with the analog stick; F1 opens picture, sound and control settings
- All 15 levels, the films, music and saves. F1 > Extras can open all levels and give endless lives or energy

## You need

- An Apple Silicon Mac with macOS 15 or later, and Apple's free Command Line Tools (the launcher offers to install them)
- Modern Windows version, when released: a PC with 64-bit Windows 10 or 11 and a graphics card with a Vulkan driver. All that is needed to build comes with it
- An ISO image of your own English PC disc from 1999, and 2 GB of free disk space for the build

## Building it

`Launcher/package.sh` makes the launcher and its disk image in `work/release`, next to this folder. It needs the kit from
Need for Speed Classics 0.2.1 in `work/kit`. `Launcher/test.sh <disc.iso>` tests the result from end to end.
`tools/build.sh` makes a development build from `work/toy2/game`.

The Windows version is packaged on a Mac too, with Homebrew's `llvm`, `lld` and `makensis`. `tools/win_kit.py` makes its kit from
an installed Need for Speed Classics 0.2.1 for Windows, `Launcher/win/package.sh` the launcher and setup program, and
`tools/build_win.sh` a development build. `Launcher/win/test_mac.sh` tests building a game under Wine, `Launcher/win/test.sh` the
whole on a PC, in Git Bash.

| Folder | What it is |
| --- | --- |
| `Launcher/` | The launcher, and the script that builds the game on the player's Mac; `win/` has the same for Windows |
| `games/toy2/` | What is particular to this game |
| `runtime/` | DirectDraw 4, Direct3D 6, DirectSound, DirectInput, the MPEG films and other Windows parts the game calls |
| `recomp/` | The x86 to C translator |

GPL-3.0-or-later. See `NOTICE` for what it is built on. Not affiliated with Disney, Pixar, Activision or Traveller's Tales.
