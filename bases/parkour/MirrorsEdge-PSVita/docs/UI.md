# The game's Scaleform UI: inventory, first-level use, and a Vita replacement

Status: measured on the host (Apple M5), no Vita hardware run. Code:
`src/host/amr_ui.cpp` (inventory and route counters), `src/core/natives_gfx.{h,cpp}`
(the script-side contract), `tests/unit/test_gfx.cpp`. Game data stays outside the
repository: SWF payloads are written to `../amr-data/ui/`.

The HUD, menus and subtitles are **not one Scaleform runtime**. The game has six
`GFxMovieInfo` assets (GFx files, not raw SWF), all ActionScript 2, and the engine
draws dialogue subtitles and the loading screen outside Scaleform. The first level
starts two movie players (HUD and pause menu) and then makes one ActionScript call
per tick; no menu, no subtitle movie and no loading movie is opened by script in the
900-tick level or in `--route chapter1_first_event`.

## Commands

```
cmake -S . -B build/host-ab -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/host-ab

# inventory, tag tables, textures, extraction (writes ../amr-data/ui/*.gfx)
./build/host-ab/amr_ui --packages ../amr-data/packages --out ../amr-data/ui --list --full

# UnrealScript -> ActionScript entry points, with callers
./build/host-ab/amr_ui --list --as-calls

# GFxMovie subclasses and their defaults
./build/host-ab/amr_ui --list --classes GFxUI.GFxMovie
./build/host-ab/amr_ui --list --functions AliceGame.AliceGFxMovie_HUD

# first-level and route traffic
./build/host-ab/amr_ui --route default --ticks 900
./build/host-ab/amr_ui --route chapter1_first_event --ticks 900
```

The inventory reads the cooked packages directly (`GFxUI.GFxMovieInfo.RawData`).
Payloads are GFX v8 (`GFX` magic, 1280x720, 30 fps), not `FWS`/`CWS` SWF. Tags are
the SWF tag stream plus Scaleform's exporter tags 1000-1009; `amr_ui` parses both.
ActionScript was decompiled with **JPEXS Free Flash Decompiler 26.4.0** (GPL-3.0),
installed outside the repository; FFDec's GFX support reads the stripped payloads.
No Scaleform SDK code is used.

## Inventory

Six assets, 399,902 B of GFX payload, all version 8 and ActionScript 2 (DoAction/
DoInitAction; no DoABC). Sizes are the `RawData` byte arrays.

| asset (`AliceGameUI.*`) | GFX B | frames | AS2 B | AS functions | shapes | text fields | sprites | fonts | textures | mip0 KiB | imports |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `HUD.HUD` | 146,068 | 2 | 59,417 | 113 | 180 | 29 | 173 | 4 | 107 | 2,553.4 | uiShare, weapons, gfxfontlib |
| `Memories.Memories` | 27,557 | 1 | 17,004 | 14 | 28 | 8 | 30 | 2 | 18 | 1,184.0 | uiShare, gfxfontlib |
| `configuration.configuration` | 95,823 | 1 | 65,616 | 149 | 44 | 75 | 69 | 3 | 31 | 4,093.0 | uiShare, gfxfontlib |
| `inGameMenu.inGameMenu` | 34,635 | 2 | 27,985 | 24 | 14 | 20 | 18 | 2 | 20 | 638.0 | configuration, memories, uiShare, weapons, gfxfontlib |
| `uiShare.uiShare` | 57,637 | 1 | 17,942 | 33 | 80 | 18 | 111 | 1 | 78 | 1,353.0 | gfxfontlib |
| `weapons.weapons` | 38,182 | 1 | 19,004 | 26 | 30 | 49 | 55 | 2 | 28 | 1,101.0 | uiShare, gfxfontlib |
| **total** | **399,902** | 8 | **206,968** | **359** | **376** | **199** | **456** | **14** | **282** | **10,922.4** | |

"frames" is the main timeline header count; the tag counts include every sprite
timeline (HUD alone has 888 `ShowFrame` tags across 173 sprites). "text fields" is
`DefineEditText`; the initial contents are localized HTML (`FlashUI_*` keys and
`$SmallFont`/`$NormalFont`/`$ButtonFont`/`$ContentFont`). Fonts are the 14 vector
`DefineFont3` records plus the `gfxfontlib` imports; the exporter left no compacted
font data. There are no `DefineBits`/`DefineBitsJPEG`/`DefineBitsLossless` tags in
any movie: the exporter stripped every bitmap into external images. The images are
the 282 external Texture2D references and 273 `DefineExternalImage2` tags (plus five
`DefineExternalGradient` tags in the HUD).

Texture references are the `References` arrays on each `GFxMovieInfo` (Texture2D
objects). The mip0 figure uses 0.5 B/px for DXT1, 1 B/px for DXT5, 4 B/px for
A8R8G8B8 and 4 B/px for the ten `PF_Unknown` entries; the format mix is 260 DXT5,
9 DXT1, 3 A8R8G8B8, 10 unknown. The HUD's own 107 textures are 2.5 MiB; with its
two imports the visible HUD set is 213 textures and 5,007.4 KiB. The pause menu and
its configuration/memories pages add the remaining 5.8 MiB. No texture is shared
between the assets: the exporter copies them into each package.

`GFxUI.GFxMovie` declares 49 natives; the whole `GFxUI` package declares 126
native functions that our runtime now registers. `docs/SCRIPT_SMOKE.md` ranks
`GFxMovie.ActionScriptVoid` as the top GFx native (178 failed calls); that is the
script-side call surface, not a renderer.

## Which classes use the assets

`GFxUI.GFxMovie` has ten game subclasses in `AliceGame`:

| class | MovieInfo in its CDO | role |
|---|---|---|
| `AliceGame.AliceGFXMovie` | None | base: callbacks, profile, DLC, key binds |
| `AliceGame.AliceGFxMovie_HUD` | None in the CDO; the placed archetype `AliceGameUI.HUD.HUD_1` sets `AliceGameUI.HUD.HUD` | first-level HUD |
| `AliceGame.AliceGfxMovie_inGameMenu` | None in the CDO; archetype `AliceGameUI.inGameMenu.inGameMenu_1` sets `AliceGameUI.inGameMenu.inGameMenu` | pause menu |
| `AliceGame.AliceGFxMovieGameMenu` | None | title/game menu |
| `AliceGame.AliceGFxMovie_BlockChess` | None | chess puzzle overlay |
| `AliceGame.AliceGFxMovie_Credits` | None | credits |
| `AliceGame.AliceGfxMovie_musicChallenge` | None | music challenge |
| `AliceGame.AliceGfxMovie_riddle` | None | riddle overlay |
| `AliceGame.AliceGfxMovie_titlePlayerMenu` | None | title player menu |
| `AliceGame.GFxMovieHudMenu` | None | HUD menu helper |

Only the two archetypes carry a `MovieInfo` object reference in the packages; the
other classes set it at runtime (title screens and puzzles are not part of the first
level). Both archetypes set `ExternalInterface` to themselves, so every
`ExternalInterface.call("...")` in ActionScript resolves to a function on the movie
player object's class — `AliceGFXMovie` or its subclass — not to a separate object.
That is the callback contract below.

Assets are referenced from GFX, not from UnrealScript bytecode: no `GFxMovieInfo`
object constant appears in any function. The links are `ImportAssets2` tags:
HUD imports `uiShare` and `weapons`; inGameMenu imports `configuration`,
`memories`, `uiShare` and `weapons`; every asset imports `gfxfontlib`. The HUD root
script also does `loadMovie("/ package/AliceGameUI/ingameMenu/ingameMenu.swf")` in
`openMenu()`.

## What the first level and the route actually call

`amr_ui --route default` and `--route chapter1_first_event`, 900 ticks at 30 Hz:

| item | default | chapter1_first_event |
|---|---:|---:|
| GFx native calls | 906 | 906 |
| `GFxMovie.Start` | 2 | 2 |
| `GFxMovie.Advance` | 2 | 2 |
| `GFxMovie.SetFocus` | 2 | 2 |
| `GFxMovie.ActionScriptVoid` | 900 | 900 |
| `GFxMovie.Close` / `Invoke` / `GetGameViewportClient` | 0 / 0 / 0 | 0 / 0 / 0 |
| movies started | HUD, inGameMenu | HUD, inGameMenu |
| script error groups | 0 | 0 |
| actors live | 527 | 527 |

Call tree, from the caller counter:

- `AliceGame.AlicePlayerController.PostBeginPlay` starts both movie players and sets
  focus on each (one `Start`, one `SetFocus` per movie).
- `AliceGame.AliceGFXMovie.Start` calls `GFxUI.GFxMovie.Start` and then `Advance`.
- `AliceGame.AliceGFxMovie_HUD.UpdateTargetPositionNULL` calls
  `ActionScriptVoid("_root.addPoint")` once per tick: 900 of the 900 ActionScript
  calls. `addPoint` moves the lock-on icon; with no target it receives (0,0) and
  hides it.

No script in this run opens the pause menu, a subtitle or a loading screen. The two
`Start` calls load HUD and inGameMenu (and, through `ImportAssets2`, the four
imported movies) at level start; the menu is only visible when the player presses
the menu input, which calls the HUD's `openMenu` -> `loadMovie(ingameMenu.swf)`.

## What each movie draws and does

Decompiled ActionScript source is 9,767 lines total (HUD 2,803; inGameMenu 1,168;
uiShare 920; weapons 775; configuration 3,396; memories 705). The following is a
behaviour summary, not a copy of the source.

### HUD (`AliceGameUI.HUD.HUD`)

Two-frame root timeline, 113 functions, 2.8k lines. On frame 2 it reads the platform
(`GetPlatform` -> 1 pc, 2 xbox, 3 ps3), builds the `%MOVE%`/`%WEAPON%`/`%CAMERA%`/
`%JUMP%`/`%SHRINK%`/`%MELEE%`/`%RANGED%`/`%JOURNAL%`/`%OBJECTIVE%`/`%PREVIOUS%`/
`%NEXT%`/`%LOCKON%`/`%SPRINT%` key-name tables for each platform, sets the stage to
1280x720, creates 16 rose clips, reads `getAliceHealth`/`getAliceHealthMax` through
`ExternalInterface`, sets both ammo widgets to 1/1 and calls `stop()`.

- **Health**: one rose per 8 HP (`ceil(hp/8)`), up to 16 roses, one branch per 8 max
  HP; full roses stop on frame 9, the last rose on frame `hp % 8 + 1`; damage
  shakes the bar and drops a `rose_fall` clip; the bar fades after 20 s.
- **Teeth** (XP): a text counter shown for 5 s.
- **Weapons/ammo**: five weapon slots, teapot cannon and eyestaff ammo bars with
  heat overlays; `changeRangedWeapon`, `showAmmoUI` and `checkRangedWeapon` (which
  calls `IsPepperGrinderAvailable`/`IsTeapotCannonAvailable`) update them.
- **Lock-on/target**: `addPoint(x,y,type,scale,name,hp)` moves/scales the lock point,
  `normalLock`/`urgentLock` frame by target type, `UpdateAimTargetUI` switches the
  aim frame, `ShowLockOnIndicator` fades the black lock background, `toggleCritical`
  swaps normal/urgent. Off-screen targets get (10000,10000).
- **Hints and prompts**: `inspect_des`, `poi_des`, `hint`, `showCat`, `showMemory`,
  `ShowInteractPressX` (countdown), `ShowCancelMatineeHint`, `ShowLockOnUIHint`,
  `ShowPOIUIHint`, `showTutorial`, `showChapter`, `showEnemy`, `showInspect`; text
  goes through `changeKeywords`, which substitutes the `%KEY%` tokens and converts
  `[styleN]` markers to HTML font tags.
- **Objectives/chess**: `addObjectiveText` keeps the last two messages visible,
  slides older ones up and removes them after a fade; `addChessText` keeps five
  chess lines, one per 1.5 s.
- **Hysteria**: ring of 360 mask segments (`HysteriaInto`, `CancelHysteriaCount`,
  `HysteriaOut`, `HysteriaReady`).
- **Bomb, death, puzzles**: `BombCount` rotates the bomb sprite, `showBombHit` shows
  it, `ShowBombCountDown` updates its number; `showDeath` attaches the death panel
  whose buttons call `deathQuitGame`/`deathRestartGame`; block/chess step counters.
- **Save/stream**: `ShowSaveOrLoadHint` and `ShowStreamHint` toggle the bottom-right
  saving/streaming icons; `ShowSaveHint` is the same icon without create/destroy.
- **Cinematic/HUD visibility**: `SetCinematicMode(true)` remembers the health/teeth/
  weapon alpha, hides them and clears hints; `hideHUD`/`showHUD` toggle
  `_root._visible`.
- **Pause**: `openMenu` attaches a loader and loads `ingameMenu.swf`; `closeMenu`
  unloads it. The HUD itself has no pause panel.

### Pause menu (`AliceGameUI.inGameMenu.inGameMenu`)

Two frames, 24 functions, 1.2k lines, 20 textures. Five radial entries: Weapons,
Memories, Configuration, Restart, Main Menu. The stick position selects a sector
(`SetInput(x,y)` maps y/1000 through six ranges), rotates the hand and clock, and
`doUpEvent`/`doDownEvent`/`doEnterEvent`/`doBEvent` drive the selection; `openPopup`
is a restart/main-menu confirmation; `continueGame` closes the menu. It imports
configuration, memories, weapons and uiShare, so opening it loads the rest of the UI.
Sound is sent back through `ExternalInterface.call("PlaySound", "HandMoveSound" |
"SelectSound" | ...)`.

### Configuration (`AliceGameUI.configuration.configuration`)

One frame, 149 functions, 3.4k lines, 75 text fields, 4.0 MiB of textures. Video
(resolution, gamma, anti-aliasing, post-process, motion blur, stereo 3D, dynamic
shadows), audio (music/voice/effect volume), controls (key binds, invert Y, mouse
speed, lock-on type), PhysX level, subtitles and reset/defaults. 51 `PlaySound`
calls and 45 other get/set `ExternalInterface` callbacks. It is a page of the pause
menu, not a first-level overlay.

### Memories (`AliceGameUI.Memories.Memories`)

One frame, 14 functions, 0.7k lines, 18 textures. A collectible viewer: pages of
memory fragments (`getMemoryFragmentByType`, `getChapterMemory`, `getBigMemoryArray`,
`getNormalMemoryArray`), `PlayMemory`/`StopMemory` for Bink playback and
`SetRenderSubtitles` for the memory's subtitles. It is opened from the pause menu.

### Weapons (`AliceGameUI.weapons.weapons`)

One frame, 24 functions, 0.8k lines, 28 textures. Four weapon cards (Vorpal Blade,
Hobby Horse, Pepper Grinder, Teapot Cannon), card flip/selection, upgrade level and
XP display (`getWeaponUpgradeXp`), availability checks and `upgradeWeapon`;
`fscommand("onWeaponTutorialClose")` closes the tutorial. Opened from the pause menu.

### uiShare (`AliceGameUI.uiShare.uiShare`)

One frame, 33 functions, 0.9k lines, 78 textures, 71 `ExportAssets` tags. Shared
button icons for all platforms (`icon_xbox_*`, `icon_ps3_*`), `pc_button`/`pc_button_on`,
and the tooth-fairy minigame (`toothFairy`, `toothFairyCat`). `fscommand("Quit")`
and `fscommand("Reset")` come from the tooth-fairy minigame. Loaded by the HUD and
by every menu.

### Subtitles

There is no subtitle `GFxMovieInfo` asset and no movie name that mentions
subtitles. Dialogue subtitles are the engine path: `Engine.PlayerController` has
`Subtitles`/`SubtitleFont`/`OnQueueSubtitles` and `SetShowSubtitles`/
`SetRenderSubtitles`/`IsShowingSubtitles`; `AliceGame.AliceGameEngine.ExecSubtitles`
is an empty 24-byte function. `FlashUI_Subtitles` is a localization key used by the
configuration menu. `AliceGFXMovie.SetRenderSubtitles` exists, but its only caller
in the UI is the Memories movie (for Bink playback). Replacing Scaleform therefore
does not replace dialogue subtitles; they stay with the engine text path.

### Loading

There is no loading `GFxMovieInfo` asset. The loading screen is the Bink path:
`GameFramework.GamePlayerController.ShowLoadingMovie`, `AlicePlayerController.
LoadingBinkIsFinished`/`LoadingMapIsStart`, and the `Engine.GameViewportClient.
LoadingMessage` string. The HUD only provides the save/stream icons
(`ShowSaveOrLoadHint`, `ShowStreamHint`). Loading is outside this replacement.

## UnrealScript -> ActionScript entry points

67 distinct `ActionScriptVoid` paths and 7 `Invoke` methods are passed by constant in
`AliceGame` bytecode. They are `_root.*` functions in the HUD root timeline (the two
`profile.content.*`/`config.config...` paths belong to the title/player menus). The
first-level subset is in bold.

| group | paths |
|---|---|
| visibility / cinematic | **`showHUD`**, **`hideHUD`**, **`SetCinematicMode`**, **`ReSetUIAfterLoadCheckPoint`** |
| health / teeth | **`UpdateAliceHealth`**, **`notifyUIUpgradeHealth`**, **`showHealthyUpgrade`**, **`UpdateTeeth`** |
| weapons / ammo | **`changeRangedWeapon`**, **`changeWeapon`**, **`forceUpdateEyestaffAmmo`**, **`forceUpdateTeaPotAmmo`**, `UpdateEyestaffAmmo`, `UpdateTeaPotAmmo`, `showAmmoUI`, `ShowAmmoUI` (Invoke), `showWeaponFound`, `showWeaponUpgrade`, `UpdateEyestaffAmmo`/`UpdateTeaPotAmmo` (Invoke) |
| target / lock-on | **`addPoint`**, **`UpdateAimTargetUI`**, **`ShowLockOnIndicator`**, **`ShowLockOnUI`**, `ShowAimIndicator`, `ChangeAimIcon`, `toggleCritical`, `ShowLockOnUIHint`, `UpdateCrossHair` (addPoint) |
| prompts / objectives | **`showInteractDescrible`**, **`showInteractPressX`**, **`showPoiuiHint`**, **`showCat`**, **`showMemory`**, **`addObjectiveText`**, `ShowCancelMatineeHint`, `showChapter`, `showEnemy`, `showInspect`, `showTutorial`, `showLockOnUIHint`, `setMemoryCount` |
| puzzles | `showChessPuzzleLeftStep`, `showBlockPuzzleLeftStep`, `ShowEmoInhabit`, `HideEmoInhabit`, `showMoveCircle`, `closeMoveCircle`, `ShowResolutionConfirm` |
| hysteria / bomb / death | **`HysteriaInto`**, **`HysteriaOut`**, **`HysteriaReady`**, `CancelHysteriaCount`, `CancelHysteriaReady`, `BombCount`, `showBombCountDown`, `showBombHit`, **`showDeath`**, `deathQuitGame`, `deathRestartGame` |
| menu / profile / misc | **`openMenu`**, `SetInput`, `gotoPage`, `backAliceKey`, `ChangeResolution`, `SetupResolution`, `changeSelfToResolution`, `finishChangeDress`, `newGame`, `CreateMainMenu`, `closeRedeemPurchasePop`, `...doCallBack` (3 paths), `sendUserProfileList` |
| save/stream | **`ShowSaveHint`**, **`ShowSaveOrLoadHint`**, **`ShowStreamHint`** |

Bold is used for the widgets recommended for M5. The list is a measurement, not a
guess: `amr_ui --as-calls` walks every function's bytecode and pairs each
`FinalFunction GFxUI.GFxMovie.ActionScriptVoid` with the first string constant that
follows it in the parameter stream.

## ActionScript -> UnrealScript callbacks

`ExternalInterface` on both placed movie players points at the movie object itself,
so the callback name is a function on `AliceGFXMovie`/`AliceGFxMovie_HUD`/
`AliceGfxMovie_inGameMenu`. The decompiled movie source sends these names:

| movie | callback names (calls) |
|---|---|
| HUD | `SetFocus` (5), `setFocus` (3), `pauseGame` (6), `PlaySound`, `PlayTutorialSound`, `GetPlatform`, `GetCalloutPlatform` (4), `getAliceKeyBind`, `getAliceHealth`, `getAliceHealthMax`, `getTeethNumber`, `IsPepperGrinderAvailable`, `IsTeapotCannonAvailable`, `PS3UseCircleToAccept`, `closeMoveCircle`, `deathQuitGame`, `deathRestartGame`, `onRiddleAnswerCorrect`, `onRiddleAnswerWrong`, `onRiddleWinExit`, `onRiddleLoseExit` |
| inGameMenu | `PlaySound` (8), `CanPressRestartGame`, `canUpgradeWeapon`, `canWeaponUpgrade`, `IsPlayingBinkFile`, `GetPlatform`, `PS3UseCircleToAccept`, `getTeethNumber`, `getHealthUpgradePickupCount`, `GetMapName`, `getMemoryCompleted`, `getMemoryFragment`, `getSnoutByChap`, `getSecretPickByChap` (2), `getCaveCompleted`, `restart`, `backMainMenu`, `continueGame` |
| configuration | `PlaySound` (51), `GetCalloutPlatform`, `GetNumOfSupportedResolutions`, `GetSupportedResolutions`, `SetGFXMovie`, `changeDifficulty`, `getAliceKeyBind`, `setAliceKeyBind`, `get/set` for gamma, invert Y, lock-on type, mouse speed, music/voice/effect volume, resolution X/Y, anti-alias, post-process, motion blur, dynamic shadows, stereo 3D, PhysX, subtitles; `interface_SaveConfigData` (7), `interface_ResetConfigData` (3), `leaveControl`, `setKeysDefault`, `setInGameVideoDefault`, `setVideoDefault`, `setScreenResolution` |
| memories | `PlaySound` (8), `PlayMemory` (2), `StopMemory` (5), `SetRenderSubtitles` (3), `getMemoryCompleted` (3), `getMemoryFragment` (2), `getMemoryFragmentByType` (6), `getUIMemory`, `setUIMemory`, `interface_SaveConfigData`, `shouldUnlockAllMemory` |
| weapons | `PlaySound` (9), `GetEyeStaffLevel`, `GetHobbyHorseLevel`, `GetTeaPotLevel`, `GetVorpalBladeLevel`, `getAbilityGot`, `getTeethNumber`, `getWeaponUpgradeXp`, `finishFirstWeaponUpgrade`, `upgradeWeapon`, `setTeethNumber`, `pauseGame` |
| uiShare | `PlaySound` (20), `PS3UseCircleToAccept` (2), `pauseGame`, `closeMoveCircle` |

`fscommand`/`FSCommand:` URL callbacks (handled by
`AliceGame.AliceGFxFSCmdHandler.FSCommand` and
`GFxUI.GFxFSCmdHandler_Kismet.FSCommand`): HUD `blockpuzzleReset`,
`blockpuzzleSkip`; uiShare `Quit`, `Reset`; weapons `onWeaponTutorialClose`. No
FSCommand was sent in the 900-tick level or route.

The first-level route only exercises the HUD's `addPoint` entry point. The other
callbacks exist but need gameplay or a menu to reach them.

## Options for the Vita

### (a) Native reimplementation per movie

C++ widgets drawn through the existing GXM UI pass (`src/vita/render.h`'s
`build_ui`, 512 quads, 24-byte UI vertices, orthographic WVP, `draw_text` with a 5x7
font atlas). The same UnrealScript calls drive a widget state machine. No AS VM.

- Assets: keep the six movies' layouts but bake them offline. The HUD set (HUD +
  uiShare + weapons) is 4.9 MiB at mip0; downscaling the 1280x720 art to the Vita's
  960x544 cuts it to about 2.8 MiB before atlas packing. The pause menu adds the
  rest only when opened. A 512x512 icon atlas plus one 1024x512 HUD atlas is enough
  for the first-level widgets; the current renderer's 512-quad pass covers them in
  under ten textured draws if the atlas is packed by state.
- Code: about 20 visible widgets (health bar with 16 roses, teeth toast, five weapon
  slots, two ammo bars, lock point, hints, two-line objective list, five-line chess
  list, bomb, save/stream icon, death panel, hysteria ring, move circle, puzzle
  counters, cinematic fade). The M5 subset is about 10 widgets and 25 entry points;
  a first implementation is a few thousand lines of C++ (the existing AnimTree
  runtime is a comparable size).
- Strengths: deterministic, no proprietary runtime, reuses the GXM pass, memory
  can be budgeted and the first level only needs the HUD set. Weaknesses: every
  menu page and animation is hand-written; the pause menu's 149-function
  configuration page is significant work.

### (b) SWF/ActionScript subset player

The payloads are GFX, not SWF: `GFX`/`CFX` magic, exporter tags 1000-1009,
stripped external images. The fonts are vector records, not embedded glyph textures. A player must first accept the GFX container, then
implement AVM1, the display list, text layout, the tween/interval helpers and
`ExternalInterface`/`fscommand`. The six movies contain 206,968 B of AS2 bytecode
and 359 functions; the decompiled source is 9.8k lines, but the language and API
surface is the real cost, not the line count.

| project | licence | AS coverage | GFX | Vita feasibility |
|---|---|---|---|---|
| Ruffle | MIT / Apache-2.0 | AVM1 language 99%, API 82%; AVM2 90%/82% | SWF only | Rust + wgpu/canvas; no Vita or GXM backend; desktop/web target, large dependency set |
| Lightspark | LGPL-3.0 | AS3 focus, AVM1 via Gnash fallback | GFX support is in its unreleased "NEXT" changelog, not in 0.9/0.10 | C++/OpenGL/SDL2/ffmpeg/curl; 720k LOC; desktop GL, no GXM port |
| Gnash | GPL-3.0 | AS2 about 80%, SWF <= 9 | no GFX | dead since 2012; AGG/Cairo/OpenGL, large; GPL |
| GameSWF / Swfdec | GPL / LGPL | AS2 partial | no | unmaintained; no GFX; no text/tween completeness |
| FFDec | GPL-3.0 | decompiler only | yes | Java tool, offline use only |

Ruffle and Lightspark are useful as references or offline converters, not as Vita
runtime dependencies. A from-scratch AVM1 interpreter would be a multi-month project
before the first HUD pixel, and would still need the GFX container, the stripped
font paths and the callback bridge.

### (c) Hybrid

Bake the GFX layout and art offline (amr_ui's tag parser plus FFDec for shapes,
text styles and exported symbol bounds), store a compact scene file, and implement a
small native widget/state machine driven by the same UnrealScript entry points.
Use a tiny tween/interval helper (the AS tween code is the same ~200-line library in
every movie) instead of an AS VM. This keeps the exact layout and art, avoids the
language surface, and leaves the door open to adding a real AS2 interpreter later if
a menu's logic becomes too intricate.

## Recommendation

Choose **(c)**, delivered as native widgets for M5. The measurements support it:

- The first level only calls `Start`, `SetFocus`, `Advance` and one
  `ActionScriptVoid` per tick; there is no per-frame AS logic to interpret.
- The HUD set is 4.9 MiB at mip0 and can be downscaled/atlased to about 3 MiB; the
  pause menu is loaded only on demand.
- The script contract is 67 `_root` paths and about 70 callback names; the M5
  subset is 25 paths.
- The GXM UI pass already exists; the missing work is layout/art baking and the
  widget state machine, not a new renderer.

### Widgets and calls to implement first (M5)

| order | widget | entry points | notes |
|---:|---|---|---|
| 1 | HUD root and cinematic hide | `ShowHUD`, `hideHUD`, `SetCinematicMode`, `ReSetUIAfterLoadCheckPoint` | one draw list, alpha/visibility only |
| 2 | Health | `UpdateAliceHealth`, `notifyUIUpgradeHealth`, `showHealthyUpgrade` | 8 HP per rose, 16 roses, damage shake/fade |
| 3 | Weapon slots and ammo | `changeRangedWeapon`, `changeWeapon`, `UpdateEyestaffAmmo`, `UpdateTeaPotAmmo`, `forceUpdateEyestaffAmmo`, `forceUpdateTeaPotAmmo`, `ShowAmmoUI` (Invoke), `ShowLockOnUI` | five slots, two heat bars |
| 4 | Lock-on/target | `addPoint`, `UpdateAimTargetUI`, `ShowLockOnIndicator`, `ChangeAimIcon`, `toggleCritical` | one sprite, three target types |
| 5 | Interaction prompts | `ShowInteractDescrible`, `ShowInteractPressX`, `ShowPOIUIHint`, `ShowCancelMatineeHint`, `showCat`, `showMemory` | HTML-to-plain text, `%KEY%` substitution |
| 6 | Objectives and chess | `addObjectiveText`, `addChessText` (Invoke) | 2 and 5 visible lines, slide/fade |
| 7 | Save/stream hint | `ShowSaveHint`, `ShowSaveOrLoadHint`, `ShowStreamHint` | bottom-right icon |
| 8 | Teeth and death | `UpdateTeeth`, `showDeath` | text toast; death panel with two callbacks |
| 9 | Hysteria/bomb | `HysteriaInto`, `HysteriaOut`, `HysteriaReady`, `BombCount`, `showBombCountDown`, `showBombHit` | ring masks and bomb sprite |
| 10 | Pause menu | `openMenu` on the HUD; `SetInput`, `gotoPage`, `continueGame`, `restart`, `backMainMenu` callbacks | defer until M6; loads configuration/memories/weapons |

Platform selection: the HUD's `GetPlatform` callback maps `1 pc, 2 xbox, 3 ps3`;
returning 3 selects the PS3 icon set, which is the closest match to the Vita's
buttons. If the runtime adds a Vita platform id, the asset needs a fourth icon row;
until then 3 is the safe value. `PS3UseCircleToAccept` should return the project's
accept convention.

### Expected native return values

| native | expected | why |
|---|---|---|
| `GFxMovie.Start` | `true` | `AliceGFXMovie.Start` tests the return and calls `Advance`/`SetFocus` only after success |
| `GFxMovie.Advance` | none | clock only; the HUD's `addPoint` does not depend on it |
| `GFxMovie.SetFocus` | none | focus/capture flags |
| `GFxMovie.ActionScriptVoid` | none | 900 calls in the route, all `_root.addPoint` |
| `GFxMovie.Invoke` | zero `GFxValue` struct | all 7 call sites discard the return; used for `ShowAmmoUI`, `showWeaponFound/Upgrade`, `addChessText`, `addObjectiveText` |
| `GFxMovie.Close` | none | unloads/unfocuses; `OnClose` event |
| `GFxMovie.GetGameViewportClient` | `None` | 18 static call sites, all in menu/travel code that checks for None; none in the first level |
| `GFxMovie.GetVisibleFrameRect` | `0,0,1280,720` | no call site in the packages; the HUD root uses the literal stage size |
| `GetVariable*` / `ActionScript*` | zero/empty | no call sites outside the smoke harness |

The `GFxMovie` variable store implemented in `natives_gfx.cpp` keeps per-movie
strings/numbers/bools/objects, so future script that calls `SetVariable*` observes
its own values; no current game code does.

## Implementation status

`src/core/natives_gfx.{h,cpp}` registers 126 GFxUI natives (all that exist in the
linked packages), keeps one `GfxMovieState` per movie, records
`ActionScriptVoid`/`Invoke`/`Start`/`Close` per movie and caller, and returns the
contract values above. It logs nothing per call and draws nothing.

`src/core/scenario.cpp` registers it after the engine and animation natives (one
line), so `amr_world` and `amr_ui` use it. That line and the `CMakeLists.txt`
entries for `natives_gfx.cpp`, `amr_ui` and `test_gfx.cpp` are in the working tree
but uncommitted: the CMake file also holds another agent's uncommitted lines, so the
shared-file rule leaves both files for the owning agent to commit. `amr_world ../amr-data/packages --ticks
900`: 527 actors, 0 script error groups, 3784 steps/tick, 0.188 ms/tick (host);
`--route chapter1_first_event` is 3808 steps/tick, 0.187 ms/tick.

`amr_ui --route default` / `--route chapter1_first_event`: 906 GFx calls, two
movies, 0 script errors; the counters are in the table above.

`amr_run` builds its own `Vm` (`src/host/amr_run.cpp`, next to its
`register_engine_actor_natives` call) and does not call
`register_gfx_natives`; its missing-native table still lists
`GFxUI.GFxMovie.GetGameViewportClient` (24 calls) and `GFxUI.GFxMovie.Invoke` (15
calls). One line next to `register_engine_actor_natives` would convert those 39
failed calls; the file is outside this brief's ownership, so it was left untouched.

`tests/unit/test_gfx.cpp` has five cases using the real packages (skipped when
absent): registration, start/close and movie identity, ActionScript path recording,
the per-movie variable store, and Invoke's zeroed return plus stage size. The unit
suite is 202 cases, 0 failed on this checkout.

## Limits

- Host measurements, not Vita hardware; the brief forbids console work. Tick times
  and call counts are the M5 laptop, not a console frame budget.
- The tag counts include nested sprites; the "text fields" are `DefineEditText`
  records, not a rendered text layout. Text shaping, HTML tags and `$SmallFont`
  metrics are not implemented anywhere yet.
- Texture mip0 sizes are computed from `SizeX`/`SizeY`/`Format`; the cooked payloads
  may use a different mip chain or TFC layout. The ten `PF_Unknown` textures are
  counted at 4 B/px.
- The first-level route starts the pause menu but never opens it; the menu's own
  callbacks were decompiled, not run. The route also does not press buttons, so the
  ActionScript `ExternalInterface` callbacks are enumerated statically from the
  decompiled source, not observed at runtime.
- FFDec is GPL-3.0 and was used as an offline tool; no FFDec code is linked into the
  runtime. No Scaleform SDK code or headers are used.
