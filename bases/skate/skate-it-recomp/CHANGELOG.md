# Changelog

## [1.1.1] (2027-01-01)

### Fixed

- RecompLauncher takes RVZ, WIA, WBFS and GCZ images as they are. It asked to make
  a plain 4.7 GB copy of them first, and said a good RVZ was not a known dump.

## [1.1.0] (2027-01-01)

### Added

- The download is a ready program: a zip for Windows and an AppImage for Linux.
  Start it, choose your disc image, and it builds the game and starts it. It is
  packed with everything it needs, so there is nothing to install or download.
- Support for RecompLauncher: setup from your disc image, the main settings on the
  game's page, and fullscreen in its controller mode.

### Changed

- The setup takes about half as long.
- Saves, settings and logs are in one data folder. To keep your progress from
  version 1.0, copy the `nand` folder and `skateit.ini` into it. The README says
  where it is.

## [1.0.1] (2026-12-31)

### Changed

- The app icon is now the orange Skate It arrow.

## [1.0.0] (2026-12-31)

First release. The download contains the build tools and the port's own code.
You need your own PAL disc of Skate It (`RVSP69`) to build the game.

### Added

- `setup.bat` and `setup.sh` build the game from a disc image (ISO, RVZ, WIA,
  WBFS, CISO, GCZ) or an extracted game folder. They check that it is the right
  release first.
- Skate 3 style controls: Flick-It tricks, manuals, nose manuals, grabs, and
  keyboard and mouse.
- Late flips in the air.
- A settings menu on Esc or RB + Start.
- Gameplay up to 240 fps at the original speed, widescreen, and up to 8 times
  the Wii's resolution.
- Controller button prompts drawn in the game's style.

### Changed from the original game

- Tricks, pushes, brakes, grabs and manuals start right away after landings,
  slides and other moves.
- Any face button or a flick gets the skater up after a fall. The original takes
  about six seconds.
- A push or flick made shortly before landing happens at the landing.
- Kickflips and other flips work out of nose grinds and tail grinds. The original
  turns some of them into a plain hop.
- Falls are a little stricter by default. The Falling setting has the original
  behaviour.

### Known limitations

- The Windows version was tested under Wine, not on a Windows PC.
- No Wii Remote speaker sound and no Balance Board.
