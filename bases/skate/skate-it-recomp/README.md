<p align="center">
  <img src="dist/skateit-recomp.png?v=2" width="112" alt="Skate It Recomp icon">
</p>

<h1 align="center">Skate It Recomp</h1>

<p align="center">
  The Wii game Skate It as a native program for Linux and Windows, played with
  a normal controller and Skate 3 style stick controls. It builds the game on
  your PC from your own copy of the disc. The download contains no game code and
  no game files.
</p>

<p align="center">
  <img alt="C++20" src="https://emblem.xdan.cc/badge.svg?label=c%2B%2B&amp;message=20&amp;look=connected&amp;labelColor=%233D3D3D&amp;color=%23F06828&amp;icon=cplusplus">
  <img alt="Python 3" src="https://emblem.xdan.cc/badge.svg?label=python&amp;message=3&amp;look=connected&amp;labelColor=%233D3D3D&amp;color=%23F06828&amp;icon=python">
  <img alt="Platform: Linux and Windows" src="https://emblem.xdan.cc/badge.svg?label=platform&amp;message=Linux%20%7C%20Windows&amp;look=connected&amp;labelColor=%233D3D3D&amp;color=%23F06828&amp;icon=linux">
  <img alt="License: MIT" src="https://emblem.xdan.cc/badge.svg?label=license&amp;message=MIT&amp;look=connected&amp;labelColor=%233D3D3D&amp;color=%23F06828&amp;icon=material-symbols:license">
</p>

<p align="center">
  <a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
</p>

<p align="center">
  <img src="docs/gameplay.png?v=1" alt="A kickflip in the native build" width="49%">
  <img src="docs/settings.png?v=1" alt="The settings menu open during a session" width="49%">
</p>

---

This is an unofficial fan project. It is not affiliated with or endorsed by
Electronic Arts or Nintendo.

## You need your own game

On the first start, the program translates the code on your disc to C++ and
compiles it, so nothing runs without a copy of the disc. Please dump your own, as
described in the
[guide from the Dolphin project](https://dolphin-emu.org/docs/guides/ripping-games/).
Don't ask for the game here, and don't share the data folder: it contains the
game's files and code.

- Only the PAL release works: game ID `RVSP69`, disc revision 0. Other regions
  contain different code. The setup checks this first.
- Disc images can be ISO, RVZ, WIA, WBFS, CISO or GCZ. An extracted data
  partition (the folder with `sys/main.dol` and `files`) works as well.

## Features

- Flick-It tricks, manuals and grabs on a controller, with Skate 3's layout
- Tricks, pushes, brakes and manuals start right away instead of waiting for the
  previous animation. A switch in the settings brings the original pauses back.
- Late flips, which the game scores and lists in its trick book but shipped
  without a way to do them
- Up to 240 fps at the original game speed
- Widescreen, resolution up to 8 times the Wii's, MSAA and anisotropic filtering
- Controller button prompts in the game's own style
- A settings menu in the game (Esc, or RB + Start)

## Requirements

- A 64-bit PC with OpenGL 3.3
- Windows 10 or 11, or a Linux distribution with glibc 2.35 or newer (Ubuntu
  22.04, Debian 12, Fedora 36)
- About 5 GB of free space besides the disc image
- A controller, or keyboard and mouse

## Install on Windows

1. Download `windows-x64.zip` from the
   [latest release](https://github.com/AquaDanCookie/skate-it-recomp/releases/latest)
   and unpack it into its own folder.
2. Start `skateit-recomp.exe`.
3. Choose your disc image, or drop it onto the window. The game starts when the
   setup is done.

## Install on Linux

1. Download `linux-x64.AppImage` from the
   [latest release](https://github.com/AquaDanCookie/skate-it-recomp/releases/latest).
2. Make it executable (`chmod +x skateit-recomp-*.AppImage`) and start it.
3. Choose your disc image, or drop it onto the window.

## The setup

The setup runs once and takes about two minutes on a 6-core PC. It needs no
internet connection and no administrator rights, and it doesn't install anything:
the compiler is part of the download. After an update that changes the game's code
it runs again by itself, without the disc image.

[RecompLauncher](https://recomplauncher.com) can do the same setup. It asks for
your disc image and has the main settings on the game's page.

The built game, your saves (`nand`), `skateit.ini` and the logs are in the `data`
folder next to the program on Windows, in `~/.local/share/skateit-recomp` on
Linux, and in the game's `recompdata` folder with RecompLauncher.

Coming from version 1.0? Copy the `nand` folder and `skateit.ini` from your old
folder into the data folder to keep your progress.

## Controls

| Controller | Action |
| --- | --- |
| Left stick | Steer, spin in the air |
| Right stick | Flick-It tricks. Held part way down or up: manual, nose manual |
| A or X | Push |
| B | Brake. A short tap does a 180 slide |
| LT, RT | Grab |
| LB, RB | Session marker |
| D-pad | Trick sets, gestures |
| Start, Back | Pause, map |
| Either stick in menus | Move the cursor |

Pull the right stick down to set up, or push it up for a nollie, then flick:

- up is an ollie, up-left a kickflip, up-right a heelflip
- a quarter roll along the edge is a pop shove-it, a half roll a 360 shove-it
- a roll that ends on a diagonal is a varial flip, and past the top a hardflip or
  inward heelflip
- a three-quarter roll is a 360 flip (left) or laser flip (right)
- a second flick in the air is a late flip

After a fall, any face button or a flick gets the skater up.

With keyboard and mouse, WASD steers, the mouse is the right stick, Space pushes,
C brakes, the mouse buttons grab, and Enter pauses.

## Settings

Esc or RB + Start opens the menu. Changes are saved to `skateit.ini`.

- **Display** has the window size, fullscreen (F11), VSync, the FPS cap, the
  gameplay frame rate above 30 fps, and the aspect ratio.
- **Graphics** has the internal resolution, MSAA, FXAA and anisotropic filtering.
- **Post-processing** has a switch for each of the game's screen effects.
- **Audio** has the volume.
- **Controls** has the button prompts, deadzone, flick strength, late flips, the
  original trick pauses, how easily the skater falls, and rumble.

## Known limitations

- PAL release only.
- Menus stay at 60 fps, because they advance one step per frame.
- Wii Remote speaker sound and the Balance Board are not emulated.
- Menus are operated with a cursor, as on the Wii.
- The Windows version has been run under Wine, not yet on a Windows PC.
- Crashes: please attach `logs/skateit.log` from the data folder to an issue.

## Build from source

With Python, CMake, Ninja, Clang 17 or newer and SDL3 installed, `setup.sh` builds
a version with the game compiled in, which is the better one for working on the
code. It also takes an extracted folder.

```sh
git clone https://github.com/AquaDanCookie/skate-it-recomp
cd skate-it-recomp
./setup.sh "Skate It.rvz"
./dist/launch.sh
```

On Windows, drop the disc image onto `setup.bat`. It downloads the build tools into
the `toolchain` folder first. The result contains the game's code, so please don't
share it. How the download is made is in [docs/internals.md](docs/internals.md).

## How it works

`tools/recomp.py` translates the PowerPC code in the disc's `main.dol` to C++,
about 36,000 functions. The runtime in `runtime/` stands in for the console:
memory, threads, the disc, saves, Wii Remotes, the audio mixer, and a renderer
that turns the Wii's graphics commands into OpenGL. More about it is in
[docs/internals.md](docs/internals.md).

## Credits

- The [Skate It decompilation project](https://github.com/zombiedestroyer29/Skate-It-Decompilation),
  whose symbol map helped to find the way through the game's code
- [Dolphin](https://dolphin-emu.org/), whose source documents the Wii's hardware
- [nod](https://github.com/encounter/nod) reads the disc images,
  [SDL](https://libsdl.org/) handles the window, sound and controllers, and
  [Dear ImGui](https://github.com/ocornut/imgui) draws the settings menu

## License

The code in this repository is under the [MIT license](LICENSE). Skate It and
its artwork belong to Electronic Arts.
