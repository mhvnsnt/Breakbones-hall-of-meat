---
title: Script that waits for the levels ahead stops the world, in slices
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [74debb77, 552ef834]
files: [src/core/me_sp01.cpp, src/core/audio_runtime.cpp, src/core/me_world.cpp, src/core/streaming.cpp, src/core/streaming.h, src/core/kismet.cpp, src/core/natives_engine.cpp, src/core/me_hud.cpp]
games: [Mirror's Edge]
---
## Problem
The game closed when the player reached the next zone before its levels. It happened in Flight with
512 records per slice, at the drop before Chase:
`OnTdBlockWhileLoading: native not implemented: TdGame.TdGameUISceneClient.OpenDiskAccessScene`.

## Cause
Four `SeqAct_TdBlockWhileLoading` in `Escape_p` guard the places where the next zone must be there.
Each calls `TdPlayerController.OnTdBlockWhileLoading`: when `IsLoadingLevel()`, it opens the panel of
`TdHUD.NotifyDiskAccess(true, 10)`, which also locks move, look and buttons, then it calls
`ClientFlushLevelStreaming`. Four natives of that path were missing. While every level arrived in one
tick, nothing was ever pending there, so the path never ran.

With the natives alone the flush would finish every level in one tick, about 3 s on the console.

## Change
What the PC does (GOG 41238, read-only disassembly):
- `OpenDiskAccessScene(Scene, optional out OpenedScene)` 0x011e6740 keeps one scene in
  `DiskAccessScene`, outside the scene stack. It gives back the open one when there is one.
  `CloseDiskAccessScene` 0x011e6810 clears it and always answers true.
- `UIScreenObject.GetPlayerOwner` 0x00c58f90 gives the player of the scene, or the first one.
  `EnableHighPrioLoading` 0x011c2b20 only changes the loader thread.
- The native tick of `TdUIScene_LoadIndicator`, 0x0129f3c0, gives the controls back: when
  `bIsLoadingLevel` is set and `IsLoadingLevel()` is false, it calls `NotifyDiskAccess(false, 10)`. No
  script does this.
- `ClientFlushLevelStreaming` 0x00fa7490 does not block. It sets `bRequestedBlockOnAsyncLoading`.
  `UGameEngine::Tick` 0x00ecde90 does the flush after the world tick, without the stride of ten walks
  between two visits (flag 0x01ffbca8). So no game time passes between the request and the last level.

What we do:
- With slices, `Kismet::flush_level_streaming` only marks the request (`Streaming::request_flush`).
- `Session::hold_for_levels` answers it before the next world tick. While a level is still to load,
  show or hide, the frame gives one slice to the levels, without the stride, and the world does not
  tick. The menu and the timers of the HUD wait too. The sounds and their subtitles play on
  (`AudioRuntime::play_on`), and what script hears of their end comes with the next world tick. The picture stays, with the PC text
  `LoadingLevelMessage` and the turning ring in the corner.
- `me_tick_load_indicator` is the native tick above. It runs before the world tick.
- After 1,800 held frames play goes on without the levels. The controls stay locked until they are in,
  as `IsLoadingLevel` decides that.
- Each wait writes two lines in `boot.log`: `level wait begins` with the action, checkpoint, position
  and missing levels, and `level wait ends` with frames and milliseconds.

Without slices nothing changes: the flush still runs at the end of the Kismet tick.

The world is held the same way, with the loading picture, while a level has
[no room in the display](rule-level-without-room.md).

## Why it is safe
Script cannot tell a wait of many frames from one long tick, because its clock, its actors and its
events do not move. The slices are the ordinary ones: same order, same start of the actors, same
display gate. A level that waits for the collector does not hold the world. Continue and a new session
do not depend on the wait.

## Proof
- `me_flight_block_while_loading_holds_the_world_in_slices`: at the four places the frame number, the
  time and the player do not move while 7, 4, 13 and 7 levels arrive, at most one per frame, and the
  locks return to their value before the trigger. Before the change all four fail.
- `me_flight_block_equals_one_flush_*`, one per place: the same session once in slices and once with
  the whole flush between two world ticks, as the PC does it, same random seed. Every live actor (place,
  speed, rotation, physics, state), every event count, the clock and the locks are compared for the 150
  ticks after. 4,315,784 lines, no difference.
- The first case also counts the samples that the voices play: at least one voice in each held tick. With the sounds held, as
  before, it is red.
- `me_save_hud_level_loading_panel_turns_without_game_time`.

## Gain
A safety net, not a speed gain: the player should never see it. With 512 records the host held the
world for 694, 204, 1,318 and 714 frames. The console raises the slice to its frame time during the
wait, because the world costs nothing then. Its duration is not measured.

## Limits and reuse
The sounds stay still while the scripts are read again after a death. On the PC the wait is short. How a stream of the PC
behaves in a long one is not checked.
A key pressed and released during the wait is lost; the PC would replay it from the message queue.
The panel is ours: the widgets of the PC scene are not built, and script writes to nothing there.
`SeqAct_WaitForLevelsVisible` sets the same PC flag. It keeps its own wait here, as before.
For another game, look for natives that read `bRequestedBlockOnAsyncLoading`.
