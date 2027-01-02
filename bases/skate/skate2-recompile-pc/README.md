# Skate 2 PC

A community Windows port of the Xbox 360 version of **Skate 2**, built with [ReXGlue](https://github.com/rexglue/rexglue-sdk). The Windows player supports Free Skate, campaign play and instant replay. Bring your own extracted copy of the [supported game revision](docs/INSTALL.md#supported-game-version).

**[Get the Windows player](https://github.com/christianortel/skate2-recompile-pc/releases/latest)** · [Setup and controls](docs/INSTALL.md) · [Display settings](docs/DISPLAY.md) · [Known issues](docs/KNOWN_ISSUES.md)

[![USB DualSense guide. Cross maps to A, Circle to B, Square to X, Triangle to Y and Options to Start.](docs/controller-guide.svg)](docs/INSTALL.md#settings-and-controls)

## Before you start

You need Windows 10 or 11 on x64, a Direct3D 12 GPU, a controller and room for a second copy of the game files. The supported file set takes about 6.8 GB plus saves and cache. The Windows launcher uses PowerShell 5.1. Direct USB DualSense input works without DS4Windows. Other controllers are still being tested.

**The player package contains no original game files.** It does not download them. Extract your own copy before importing. GitHub’s source archives are for contributors and omit the Windows player.

## Getting started

1. Download **Skate2-PC-v0.1.1-Windows-x64.zip** from [Releases](https://github.com/christianortel/skate2-recompile-pc/releases/latest) and extract the entire ZIP into a writable folder.
2. Run **Import Game Files.cmd** and select your extracted Xbox 360 game folder containing `default.xex` and `data`. This is a one-time copy and verification step.
3. Connect your controller and run **Launch Skate 2.exe**.

If the launcher requests the Microsoft Visual C++ x64 Runtime, open the included **Install Visual C++ Runtime.url**, run Microsoft's installer, then launch again. The [installation guide](docs/INSTALL.md) covers every step, the supported game revision, controls, and troubleshooting.

## Try a Free Skate session

Choose **Free Skate** and ride a short line. Open instant replay to review it. With a USB DualSense, use the diagram above to match the Xbox prompts. Press **F4** to inspect the PC settings.

To compare performance, close the game and revisit the same spot with **Launch Skate 2 - 1x Performance.cmd**. The standard launcher uses 2× rendering with unlimited FPS. Leave VSync enabled because the runtime also uses it for timing.

## Launch profiles

| Profile | When to use it |
| --- | --- |
| [2× quality](docs/DISPLAY.md#launch-profiles) | Default for **Launch Skate 2.exe** and **Launch Skate 2.cmd** |
| 1× performance | Reduce GPU load on the same route |
| Paced 60 FPS | Target steadier frame pacing with the saved quality setting |
| Experimental 4× | Try a higher rendering scale on capable hardware |

For Armoury Crate, add **Launch Skate 2.exe** as a custom game after completing the desktop import. Keep all package files together. See [Armoury Crate and ROG Ally setup](docs/INSTALL.md#armoury-crate-and-rog-ally); ROG Ally hardware has not been tested. Existing v0.1.0 players can follow the [upgrade steps](docs/INSTALL.md#saves-and-updates) without importing their game again.

Testing includes Free Skate, campaign progression, instant replay, save/reload, Alt-Tab, direct USB DualSense input, and player-package relaunch. An approximately hour-long play session progressed further through the campaign without reported glitches. These results come from one Windows PC; full campaign completion and broader hardware compatibility have not been verified. See [release notes](docs/RELEASE_NOTES.md) and [known issues](docs/KNOWN_ISSUES.md).

## Guides

| Guide | Contents |
| --- | --- |
| [Installation and controls](docs/INSTALL.md) | Game revision, package setup, controller, audio, saves, and troubleshooting |
| [Build from source](docs/BUILD.md) | Tool downloads and numbered build instructions |
| [Display and performance](docs/DISPLAY.md) | Rendering quality, FPS options, monitors, 4K, and ultrawide status |
| [Known issues and roadmap](docs/KNOWN_ISSUES.md) | Current limitations and planned work |
| [How it works](docs/HOW_IT_WORKS.md) | Recompilation approach and project credits |

## Reporting a problem

Found a glitch, crash, or installation problem? **[Submit a bug report](https://github.com/christianortel/skate2-recompile-pc/issues/new/choose)** so we can investigate. The form asks for the version, hardware, launcher, location, and steps to reproduce. Screenshots and short clips help. Remove personal paths from logs before sharing; do not upload game files or saves.

## License and credits

Newly authored port code and documentation are [MIT licensed](LICENSE). Dependencies and derived patches retain their respective licenses; see [third-party notices](THIRD_PARTY_NOTICES.md) and [credits](docs/HOW_IT_WORKS.md#credits).

This is an independent fan project, unaffiliated with EA or its licensors. Skate 2 and its original game content belong to their respective rights holders. The project license does not cover the original game, its assets, or generated game-derived code.
