---
title: A clip starts again when its node becomes relevant
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [ebe335bc]
files: [src/core/animtree.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A clip that came back into the tree went on from where it had been left. The first stride of a policeman after his start
was on the wrong foot.

## Cause
The PC tells a node when its weight leaves 0 (`TickAnimNodes` 0x00d1dc40, virtual +0x14c, 0x00cec560). The script of
`TdAnimNodeSequence` answers `OnBecomeRelevant`. Ours only set `bRelevant`.

## Change
`me_tick_anim_nodes` sends the event to the `TdAnimNodeSequence` nodes, before `bRelevant` is set. With
`bResetOnBecomeRelevant` the script then puts a clip at its start, or a stride cycle at the phase the move has chosen
(`OverrideSynchPosOffset`), else at `SynchPosOffset`.

## Why it is safe
- The rule is in the script of the game. Only the call was missing.
- The 16 other classes that answer this event are selectors, done natively here with the same moment.
- One script call when a node comes back, none in a steady state.

## Proof
`me_flight_policemen_clips_restart_when_they_come_back`: over 220 ticks of the first squad of the Plaza, 19 clips come
back at their start and 4 strides at the phase 0.5 of the move. Without the change 8 clips of 15 do not.

## Limits and reuse
- It also applies to the player: a step of Faith can come a few ticks earlier or later, and draw another wave.
- A position given to a clip before it becomes relevant is lost, as on the PC.
- `OnCeaseRelevant` (+0x150, 0x00cec590) is not sent.
- For another Unreal Engine 3 game: look at the classes that override `OnBecomeRelevant` in script.
