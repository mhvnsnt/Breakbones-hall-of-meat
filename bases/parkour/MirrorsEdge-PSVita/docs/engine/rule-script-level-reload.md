---
title: A respawn loads the script levels again
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [c1de1ffa, c89696b9, 85041817, dd26337d, e0f10dbf, 82597354]
files: [src/core/me_sp01.cpp, src/core/kismet.cpp, src/core/streaming.cpp, src/core/streaming.h]
games: [Mirror's Edge]
---
## Problem
Flight, the lift after the rooftops. After one death there, the five men of the ambush never came
back, and a player who had pressed the lift button before the death could not press it again. The
chapter was blocked.

## Cause
Both come from Kismet events with `MaxTriggerCount` 1. On our side they stayed used after a death.
Two rules of the original were missing.

## Change
- `TdSPStoryGame.ResetLevel` only sets `WorldInfo.bReloadScriptLevels`. The native tick of the game
  engine answers it: every **visible** streamed level whose package name contains `_Spt` or `_Lw`, in
  any case, is unloaded, memory is collected once, and the same levels are loaded again. Only then
  `OnScriptLevelsReloaded` runs and resets the rest. `Session::reload_script_levels` does this.
- A streamed level adds its root sequence to `SequenceObjects` of the root of the persistent level.
  Script walks that array, so `Sequence.Reset` of a respawn also reaches the levels that are not
  loaded again (`_Slc`, art). `Kismet::list_streamed_root` does this, for Mirror's Edge.

### The first chapter kept its last roof
The levels of Edge (SP01a) came through the older loader, which cannot let go of a package with classes. So
`Edge_Pt2_Spt`, the script of the last roof, stayed through every death (boot log: `script levels kept`) and only got the
script reset. That reset does not touch the counters of a `SeqAct_Switch`. `SeqAct_Switch_16` gives the controls back after
the film of the bag, on its first count only. After the second death on that roof the film played again and the player could
never move again.

Edge now takes the arrivals and departures of the other chapters. All its script levels are new after a death. Its levels still
come in one tick, not in slices, because its display changes a whole zone at once.

A level that the linker cannot give back would still stay, and the boot log would name it. No checkpoint of chapters 0 and 1
has one.

The reload is left out when the chapter starts and on Continue: these levels have just arrived.
Continue also leaves them out of the script reset, because the PC opens a new map there and resets
nothing (`Kismet::leave_new_levels_out`, see [the setup of a policeman](rule-factory-bot-setup.md)).

### During an exchange of zones
With slices, a zone takes many frames to come and to go, so a respawn can fall in the middle.

- **What still comes.** The reload used to finish every pending level in one tick: 11 levels, 2.6 s on
  the host. `Streaming::Only` now limits its ticks to the script levels. The others go on in slices. A
  level that was still private starts its read again.
- **The levels of the checkpoint.** 0x011c6360 first finishes every pending level, so the PC respawns
  with all of them in place. The player needs those of the checkpoint. When one is wanted and not
  visible, `finish_checkpoint_reload` keeps `bReloadScriptLevels` set and the world waits for it in
  slices, as in [rule-block-while-loading](rule-block-while-loading.md). Then the reload and
  `OnScriptLevelsReloaded` run, before the next world tick. `boot.log` says `level wait begins respawn`.
- **What has to leave.** The PC function takes every visible level and sets `bShouldBeLoaded`,
  `bShouldBeVisible` and `bShouldBlockOnLoad` again (0x380). It cannot keep a level that script has
  released: a restart from the menu fades for 0.5 s, kills the player and waits for the respawn, hides
  go on every 11 engine ticks meanwhile, and the menu entry is off while `IsStreamingLevels()`
  (0x0129e780). Ours restarts at once and hides take longer, so such a level can still be visible. It
  came back for good. Now a level that is no longer wanted is left out and leaves in its slice.

## Why it is safe
The steps are those of a checkpoint restore, now shared with it: ask for the unload, check that
nothing stays, load, check that everything is there. A failure stops the game with a reason in the
boot log instead of going on with half a level. The runtime keeps its own list of root sequences, so
the added entries are not ticked twice.

## Proof
- PC, `UTdGameEngine::Tick` 0x011c8150 and the reload 0x011c6360.
- PC run of `tools/pc_oracle/tapes/sp01b_lift_death.tape`: at the respawn the objects of
  `Escape_R1_Spt`, `Escape_R1-St1_Spt` and `Escape_R1_LW` are new, all their trigger counts and
  `RemoteEvent_11` of `Escape_R1-R2_Slc` go back to 0, the lift is down and closed, the men come again
  and the button works.
- Unit tests `me_flight_lift_squad_comes_back_after_a_death` and
  `me_flight_lift_button_works_after_a_death_and_leads_to_the_plaza`.
- `me_flight_death_keeps_an_exchange_in_slices`: 11 levels asked, then a death. At most one arrives in
  a tick, before the change all 11. The new body comes at the same tick, 94, and all 11 are there at the end.
- `me_flight_respawn_waits_for_the_levels_of_its_checkpoint`: the floor of the checkpoint is missing at
  the respawn. The world waits, one level per tick, and the new body stands on it.
- `me_flight_restart_does_not_bring_back_a_departing_script_level`: `Escape_R1_Spt` and `Escape_R1_LW`
  released, then a restart from the menu or a death. Before the change both stay loaded, in both cases.

- `me_edge_script_levels_forget_a_life` and `me_flight_script_levels_forget_a_life`: at every checkpoint, two lives, every trigger
  count and switch of the visible script levels is marked, then she comes back. Before the change `Edge_Pt2_Spt` kept 22 of them at
  each of the nine checkpoints of Edge. Now none is left. Flight had none before either.
- `tools/routes/edge-last-roof-deaths.route`: three deaths on the last roof, then the end of the chapter. Before the change it
  stops at the second film. Now it ends, and the controls come back after each film.
- A whole Edge without a death: the same at the tick 4,500, 87,438 objects compared, but for the clocks of 45 particles and
  timers, one tick ahead: the levels of the second half show in the tick that loads them, not in the next one.
- The exchange in the middle of Edge takes as long as before on the host: 311 to 356 ms, now 319 to 326.

## Limits and reuse
A level that is not of the checkpoint can appear after the respawn, where the PC has it at once.
We do not disable the menu entry during an exchange: it would stay off much longer than on the PC.
The time of the reload on the console is not measured. The boot log gives it: `script levels
reloaded`. Alice has no such flag. For another game, look for native code that reads a flag set by
its restart script.
