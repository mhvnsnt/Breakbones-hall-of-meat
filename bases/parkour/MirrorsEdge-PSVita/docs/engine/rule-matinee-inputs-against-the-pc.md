---
title: What Play, Reverse, Stop, Pause and Change Dir do to a Matinee
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [9a783d27]
files: [src/core/matinee.cpp, src/core/matinee.h]
games: [Mirror's Edge]
---
## Problem
A door that a second hit reversed jumped to its end first, and a scene that was stopped put its actors back at their
start. The PC does neither. This changes the game and nobody has played it yet.

## Cause
Each input had its own shortcut in `Matinee`. The rules are in native code: activation 0x00E52070, the update that
reads the inputs 0x00E522E0, the step 0x00E51DD0, the end 0x00E44F80, the event keys 0x00E41F70.

## Change
`MatineeClock` in `matinee.h` holds the position, the flags and these rules. Only Mirror's Edge uses it.

- One input is read per update, in this order: Play, Reverse, Stop, Pause, Change Dir. The others are dropped.
- **Play** (0x00E51D70) goes on from the present position. It rewinds only with `bRewindOnPlay`, and while the action
  plays only when `bRewindIfAlreadyPlaying` is set too. `bNoResetOnRewind` takes the place where the actors stand as
  the new start of their relative moves (0x00E51CA0).
- **Reverse** (0x00E52308) goes back from the present position.
- **Stop** (0x00E5232A) clears playing and paused. The actors stay where they are.
- **Pause** (0x00E39C90) toggles, and only while the action plays.
- **Change Dir** (0x00E39CB0) turns the direction, and also starts the action and clears the pause.
- The first update reads the input that activated the action a second time. A Change Dir on a sleeping action turns it
  twice, so it plays in its old direction.
- The end comes one update after the last position. The action then sends `Reversed` when it stands at 0 and
  `Completed` when it stands at its length (0x00E44F80). It sends nothing anywhere else.
- Event keys (0x00E41F70) fire in [last, now) going forward and in (now, last] going back. The end itself is included,
  within 0.0001 s. Sound keys fire in [last, now) (0x00E4ED20).
- The cast of a scene is bound before Play may rewind (0x00E520E8, then 0x00E520FB).

## Why it is safe
Alice and Unreal Tournament 3 keep their code path. No existing case for a skipped scene, a reload or a lift needs the
old rules:
- A skip moves the action to 0.01 s before its end as before, and it completes from there.
- A reload rewinds through `Reset` and `SetPosition(0)`, then its Stop. The actors stay at the start pose, and the action
  ends on the same tick as before.
- A lift ride is one Play from 0 to the end. Its numbers do not change.

## Proof
Function bench, 4,000 random inputs each, bit for bit the same as the PC: `matinee_start`, `matinee_update`,
`matinee_end`, `matinee_events` in `tools/pc_function_bench/cases_matinee.py`. The tool is on another branch: the merge
adds `import cases_matinee` and `CASES += cases_matinee.CASES` to `cases.py`.

Unit cases, all red on the code before:
- `matinee_me_inputs_go_on_from_the_present_position`
- `matinee_me_event_keys_fire_once_on_every_way`
- `me_flight_barge_door_goes_on_from_where_it_stands`: two hits from one side, then the way back. The game ships the
  output for a hit from the other side disabled, so that hit does nothing.
- `me_flight_level_reset_leaves_shut_lift_doors_shut`

## Gain
Doors, lifts and scenes move as on the PC when an input comes in the middle. Actions of the first two chapters that
the packages wire to such an input, read from the packages and not played:

- Stop leaves the actors: Edge_Pt1_Spt 5446, 5448, 5449, 5451, 5453, 5456; Edge_Pt2_Spt 8114, 8117, 8120, 8122;
  Escape_Intro_Spt 1965, 1966, 1972; Escape_Off_Spt 10584, 10588, 10589; Escape_Plaza_Spt 9008, 9025; Escape_St1_Spt
  14157, 14198, 14202, 14215; Tutorial_Spt 247, 249, 251, 253, 255; Tutorial_p 8590.
- Reverse from the present position: Edge_Pt1_Spt 5458; Escape_Intro-Off_Slc 2686, 2688; Escape_Intro-Off_Spt 2704,
  2705, 2706; Escape_Off 8392; Escape_Off_Spt 10578; Escape_Off-R1_Spt 5322; Escape_R1-St1_Slc 2784, 2785;
  Escape_R1-St1_Spt 3498, 3500; Escape_St1-Plaza_Spt 4985, 4986; Escape_St1 11124, 11125, 11127, 11128, 11129, 11131.
- Pause toggles, or Play resumes without a rewind: Edge_Pt1_Spt 5458, Escape_R1_Spt 10502.
- A second Play goes on without a rewind: Edge_Pt1_CS 178, Escape_R1-St1_Slc 2785, Escape_St1_Spt 14206.

## Limits and reuse
- Several inputs of one tick, and Stop or Pause on a sleeping action: see `rule-matinee-all-inputs-of-an-update.md`.
- With `bClientSideOnly` and `bSkipUpdateIfNotVisible` the PC skips the step while nobody has drawn the actors for a
  second. That is not done. No action of the first two chapters saves these flags.
- The rules are those of the engine. Another game can use `MatineeClock` after its own check against its program.
- `matinee_me_relative_move_follows_a_translating_hard_base` stops a panel that shakes on a rising lift. It stays where it is on the lift, and the lift takes it along. The case is red when a relative move forgets its base. 35 movers of chapter 2 hang on another mover this way.
