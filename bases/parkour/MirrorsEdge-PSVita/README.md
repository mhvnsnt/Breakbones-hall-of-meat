<p align="center">
  <img src="media/cover.png" alt="Mirror's Edge — PlayStation Vita" width="800" />
</p>

<h1 align="center">Mirror's Edge — PlayStation Vita Port</h1>

<p align="center">
  <img src="https://img.shields.io/badge/Resolution-960%C3%97544%20Native-1f6feb?style=for-the-badge" alt="Resolution — 960×544 Native" />
  <img src="https://img.shields.io/badge/Target-30%20FPS-2ea043?style=for-the-badge" alt="Target — 30 FPS" />
  <img src="https://img.shields.io/badge/Engine-VitaUE3%20%E2%80%A2%20Native%20SCE%20GXM-8957e5?style=for-the-badge" alt="Engine — VitaUE3 • Native SCE GXM" />
  <br />
  <img src="https://img.shields.io/badge/Campaign-Ch.%200%E2%80%939%20Playable-e11018?style=for-the-badge" alt="Campaign — Ch. 0–9 Playable" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue?style=for-the-badge" alt="License — GPLv3" /></a>
</p>

<p align="center">
  <a href="https://ko-fi.com/anezium" target="_blank"><img src="https://img.shields.io/badge/Support%20on-Ko--fi-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white" alt="Support on Ko-fi" /></a>
  <a href="https://github.com/sponsors/Anezium" target="_blank"><img src="https://img.shields.io/badge/Sponsor-GitHub%20Sponsors-ea4aaa?style=for-the-badge&logo=githubsponsors&logoColor=white" alt="Sponsor on GitHub" /></a>
</p>

Follow Faith from her first rooftop jump in *Edge* to the top of *The Shard* on **PlayStation Vita**. This unofficial port of **Mirror's Edge (2008)** targets **30 FPS** at the Vita's native **960×544** resolution.

> [!IMPORTANT]
> **[Download v0.0.6](https://github.com/Anezium/MirrorsEdge-PSVita/releases/tag/v0.0.6)** · [Installation and upgrade guide](#installation)
>
> **Upgrading from v0.0.5 or earlier?** Back up `ux0:data/MirrorsEdge/save/` and keep the app installed. You must convert your PC game again with ME-Setup v0.0.6. The new VPK cannot read the old data.

> **Powered by VitaUE3**
>
> **VitaUE3** is a C++17 runtime and offline toolchain designed to bring multiple Unreal Engine 3 games to PS Vita. On Windows or macOS, the tools convert the levels, textures, audio and movies from your own copy of the game. On the Vita, the runtime executes the original gameplay scripts and renders directly through **`SceGxm`**.

<p align="center">
  <a href="#installation">Installation</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#known-limitations">Known Limitations</a> ·
  <a href="#building-from-source">Building from Source</a> ·
  <a href="#credits--licensing">Credits</a>
</p>

---

## Highlights

- **Native 960×544 rendering.** The `SceGxm` renderer draws the city and HUD at full screen resolution with precompiled shaders.
- **Full campaign.** Play the Prologue and all nine chapters with Runner Vision, dialogue, subtitles and cutscenes.
- **Smaller game files.** With all 10 text languages and 7 voice languages, the full campaign took **6.2 GB across 84 files** in our test. Choose fewer chapters or languages in ME-Setup to save space.
- **Original 3D menus.** Jump to any installed chapter or open **Options → PS Vita** to adjust the frame rate, rear touch controls and update checks.
- **Original game logic.** The UnrealScript VM runs the retail scripts. Kismet drives level events, Matinee directs cinematics and AnimTree blends character animations as levels stream in.
- **Parkour physics.** Chain wall runs, vaults and landing rolls. Even the [Kickglitch](docs/engine/rule-wall-kick-jump-in-the-air.md) speedrun technique matches the PC game's timing 1:1. Press **L** on the first tick after a wall kick to jump again in midair.
- **Close-quarters combat.** Time a disarm to take a guard's weapon, then fire it or drop it to regain speed.
- **Native Vita controls.** Use both sticks to move and look while the shoulder buttons handle jumps, slides and rolls.
- **Persistent saves.** Keep your checkpoints and settings in `ux0:data/MirrorsEdge/save/` across compatible VPK updates.

---

## Screenshots (Real PS Vita Hardware · 960×544 Native GXM)

| | |
| :---: | :---: |
| ![The rooftops of Edge on PS Vita](media/shot-01-prologue-rooftops.png)<br>*Prologue — The Edge Rooftops (30 FPS)* | ![Runner Vision above New Eden](media/shot-02-ch5-new-eden-rooftops.png)<br>*Ch. 5 New Eden — Rooftops & Runner Vision (30 FPS)* |
| ![A firefight in the orange offices in Heat](media/shot-03-ch3-heat-atrium.png)<br>*Ch. 3 Heat — Orange Office Gunplay (30 FPS)* | ![The glass atrium inside The Shard](media/shot-04-ch9-shard-atrium.png)<br>*Ch. 9 The Shard — Glass Atrium (30 FPS)* |
| ![Faith facing a SWAT officer in The Shard](media/shot-05-ch9-swat-disarm.png)<br>*Ch. 9 The Shard — SWAT Combat (30 FPS)* | ![A helicopter pursuing Faith across the rooftops in Heat](media/shot-06-ch3-helicopter.png)<br>*Ch. 3 Heat — Helicopter Rooftop Chase (30 FPS)* |

---

## Hardware Performance (Physical PS Vita · 960×544)

| Chapter | Test run | Average FPS | Frames over 50 ms |
| :--- | :--- | ---: | ---: |
| **Prologue — The Edge** | Tool-assisted speedrun (TAS, 8 Kickglitches, 50 s) | **29.99 FPS** | 0.13% |
| **Chapter 1 — Flight** | Full automated playthrough | **29.86 FPS** | — |
| **Chapter 2 — Jacknife** | Full automated playthrough (water distortion off) | **29.65 FPS** | 0.94% |
| **Chapter 3 — Heat** | Full automated playthrough / Handheld play (374 s) | **29.88 / 29.50 FPS** | 0.55% / 0.73% |
| **Chapter 4 — Ropeburn** | Full automated playthrough | **29.90 FPS** | 0.69% |
| **Chapter 5 — New Eden** | Full automated playthrough / Handheld play (197 s) | **29.83 / 29.82 FPS** | 0.86% / 0.61% |
| **Chapter 6 — Pirandello Kruger** | Full automated playthrough | **29.94 FPS** | 0.38% |
| **Chapter 7 — The Boat** | Full automated playthrough | **29.83 FPS** | 0.50% |
| **Chapter 8 — Kate** | Full automated playthrough | **29.91 FPS** | 0.63% |
| **Chapter 9 — The Shard** | Full automated playthrough | **29.83 FPS** | 0.72% |

*Measured on physical PS Vita hardware at native 960×544 (0 VM errors across full automated campaign runs). Frame rates occasionally dip in demanding water and combat scenes.*

---

## Known Limitations

- **PC editions.** GOG 1.01 (build `41238`) is verified. A [Steam player](https://github.com/Anezium/MirrorsEdge-PSVita/issues/12) confirmed that the game runs on Vita after a movie conversion fix now included in v0.0.6. The EA App edition still needs a full test.
- **Checkpoint reloads.** The screen can stay black for 4–8 seconds after a death at demanding checkpoints.
- **Chapter 2 water.** Water distortion is off by default to keep frame rates up. To enable it, create an empty `ux0:data/MirrorsEdge/water_bend.flag` file before launch. Remove `water_bend_off.flag` if you still have it from an earlier build.
- **Visual differences.** The rooftop AC fans in Chapter 5 and the brightness of the Chapter 9 parking garage still differ from the PC version.
- **Languages.** Choose text and voice packs separately in ME-Setup. The title menu has a single language selector. Czech, Hungarian and Portuguese use English voices.

---

## What You Need

- A homebrew-enabled **PS Vita** with **VitaShell** and a USB or FTP connection.
- Your own PC copy of **Mirror's Edge (2008)**, including the movies and language packs you want to use. The downloads contain no game data.
- **Windows x64** or an **Apple Silicon Mac running macOS 13 or later** to convert the game.
- Enough space on the card for the converted files, VPK and saves. When upgrading, allow room for both versions until the transfer finishes.

## Installation

1. **Download the [v0.0.6 release](https://github.com/Anezium/MirrorsEdge-PSVita/releases/tag/v0.0.6).** Get `MirrorsEdge-PSVita-v0.0.6.vpk` and the ME-Setup archive for your computer. You can verify both against `SHA256SUMS.txt`.
2. **Extract the entire archive.** Keep the bundled tools together. Open `ME-Setup.exe` on Windows or `ME-Setup.command` on macOS.
3. **Prepare the game.** Select the PC game folder containing `TdGame` and `Engine`. Choose your languages and enter `all` for the full campaign. Select a fresh output folder outside the game directory and click **Prepare**.
4. **Transfer the data with the game closed.** In ME-Setup, select the mounted `ux0:` drive and choose **Send USB**, or connect to VitaShell on a trusted network and choose **Send data via FTP**. ME-Setup puts the new MPK2 archives in `ux0:data/MirrorsEdge/`, removes obsolete managed files and preserves `save/`. Copying files over an old installation by hand can leave outdated files in use.
5. **Install the VPK in VitaShell.** Copy the VPK to the root of `ux0:` over USB, or use **Send VPK only** over FTP and open `ux0:me_vita.vpk`. Once the app and data are both updated, launch *Mirror's Edge* from LiveArea.

See the [v0.0.6 ME-Setup guide](https://github.com/Anezium/MirrorsEdge-PSVita/blob/v0.0.6/docs/PLAYER_SETUP.md) for language combinations, disk space and transfer instructions.

**Coming from a test build with a different title ID?** Back up your previous saves first. Install `MEDGE0001` as a new app and prepare fresh data. The installer does not migrate saves between title IDs.

**Future updates.** The [built-in updater](docs/VITA_UPDATER.md) checks GitHub Releases at startup and asks before downloading the VPK. Toggle it under **Options → PS Vita → Check for Updates**. It verifies the download and preserves your saves. Check the release notes before updating to see whether you also need to convert your data again.

---

## Controls

| PS Vita input | Default action |
| :--- | :--- |
| **Left stick** | Move and strafe |
| **Right stick** | Look and aim |
| **L** | Jump, vault, climb or wall run |
| **R** | Crouch, slide or roll on landing |
| **× Cross** | Interact or confirm a menu selection |
| **○ Circle** | Quick turn (180°) or go back in menus |
| **□ Square** | Punch, kick or fire a weapon |
| **△ Triangle** | Disarm an opponent, pick up a weapon or drop it |
| **D-pad ←** | Activate Reaction Time |
| **D-pad →** | Look toward the objective |
| **D-pad ↑** | Zoom with a supported weapon |
| **START** | Pause |
| **SELECT** | Open objectives during play |

Use the **D-pad** or **left stick** to navigate menus.

With a trigger grip, enable **OPTIONS → PS VITA → GRIP L2/R2**. The rear
touchpad is off by default. When enabled, the left and right sides act as
**L2** (crouch, slide or roll) and **R2** (attack or fire). **R** turns 180°,
**Square** activates Reaction Time and **Circle** looks toward the objective.
Controller types C and D swap the left and right shoulders and both rear triggers.

---

## PS Vita Settings

At the title or while paused, open
**OPTIONS → PS VITA** to change the frame rate (30 FPS cap or unlocked up to 60 FPS),
grip controls and update checks. You can change the language only at the title.
Press **Cross** to save or **Circle** to cancel.

All installed chapters are selectable. Bonus content follows your progress.
Use `old_menus.flag` in the data root for the built-in menus.

If one save copy fails, the game keeps it as `.damaged` and uses its healthy
twin. If recovery needs your input, choose **Try again** or **Play without
saving**. See [save recovery](docs/ME_SAVE_UX.md#atomic-write-and-recovery-contract)
before starting over.

## Building from Source

To build the published version, check out the [v0.0.6 tag](https://github.com/Anezium/MirrorsEdge-PSVita/tree/v0.0.6) and use the matching ME-Setup release.

Install **CMake 3.16+**, **Ninja** and **VitaSDK** (tested with GCC 15.2). From the repository root, set `VITASDK` to your SDK directory and run the following commands.

```sh
export VITASDK=/path/to/vitasdk
export PATH="$VITASDK/bin:$PATH"
cmake -S . -B build/vita -G Ninja -DCMAKE_BUILD_TYPE=Release -DME_VITA=ON
ninja -C build/vita -j4
```

The build produces **`build/vita/me_vita.vpk`** (title ID `MEDGE0001`). Prepare the game data separately as described in [Installation](#installation).

---

## Credits & Licensing

| Contributor or tool | Contribution |
| :--- | :--- |
| **DICE / Electronic Arts (EA)** | Original developer and publisher of *Mirror's Edge* |
| **VitaSDK** | ARM toolchain, PS Vita headers and libraries |
| **stb_vorbis** by Sean Barrett | Vorbis audio decoding |
| **meshoptimizer** by Arseny Kapoulkine | Mesh optimization |
| **liblzo2** | Package decompression during conversion |
| **FFmpeg** | Offline movie conversion |
| **Ghidra** | Reverse engineering |
| **VitaShell** by TheFloW | VPK installation and file transfers |
| **vitastream** by xerpi | Video streaming from PS Vita |
| **Req** | The Prologue Kickglitch route featured in the TAS demo |

This port is free software under the **GNU General Public License v3.0**. See [LICENSE](LICENSE). Third-party components retain their respective licenses.

*Mirror's Edge* and its original content belong to their respective rights holders. This project is independent of Electronic Arts and DICE and has no official endorsement.
