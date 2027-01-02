---
title: After the wall kick she can jump in the air for one tick, the kick glitch of the speedrunners
kind: rule
scope: game
status: host-proven
commits: [fb29c29a]
files: [tests/unit/test_me_sp01_vita.cpp, src/core/me_parkour.cpp, src/core/movement.cpp, src/core/natives_engine.cpp]
games: [Mirror's Edge]
---
## Problem
Speedrunners kick off a wall run and then jump in the air, with nothing under her. It must work here as on the PC, and it must not
get lost in later speed work. It hangs on a single tick.

## Cause
READ in the scripts of the game.

- Attack during a wall run (move 4 or 5) starts `TdMove_MeleeWallrun` (62). A kick in the plain air (32) is another move.
- When its clip ends, `OnCustomAnimEnd` calls `SetMove(MOVE_Walking)`. It does not ask whether there is a floor. The physics becomes
  walking, with no base.
- The controller reads the buttons at the start of the next tick, before her physics. Walking and a jump: `HandleMoveAction` starts the
  normal jump (move 11), as on the ground. Without a jump the walk finds no floor in this tick, and she falls (move 2).
- That tick also ends the fall that she was in: her speed down goes from 1685 to 29. The jump then gives 577 up at 30 Hz.

So the press must come in the one tick after the tick in which she walks on nothing. The jump is a press, not a held button.
A key that goes down earlier and stays down does nothing.

| | Kick lasts, wall on her left (move 5) | Press | Wall on her right (move 4) | Press | The window |
|---|---|---|---|---|---|
| 30 Hz | 24 ticks | at 25 | 22 | at 23 | 1 tick, 33 ms |
| 60 Hz | 50 ticks | at 51 | 46 | at 47 | 1 tick, 17 ms |

The window is one tick at any rate, so at 30 frames per second it is twice as long in time.

The mouse wheel gives a press and a release for each notch, both before the same tick (0x00417d08: the client reads all that the
mouse has buffered). Several notches in one frame are still one jump, because the press only sets `bPressedJump`.

## Change
None in the engine. Ours did this already. Two cases hold it now.

## Why it is safe
Only tests. What must stay: `SetPhysics(PHYS_Walking)` does not look for a floor before the next move of her body, the buttons are read
before that move, and no tick is left out or put together with the next one.

## Proof
Recordings of the PC of 25 Dec 2026: a jump at each tick 0 to 32 after the kick at 30 Hz, 0 to 10 and 44 to 54 at 60 Hz, none, and the
wheel; the same for the plain air kick; a chain of two between the glass towers of The Edge at both rates. A program plays the same
keys here and compares each tick. MEASURED on the host, code of g18:

- 37 tries at 30 Hz, 25 at 60 Hz, 34 air kicks, 4 chains: the same move, physics, place and speed on every tick, to the last bit.
- The chain of two with each of 73 switches of the speed work set to the slow way, one at a time, and with all of them: the same bytes.
  With all of them also the 60 Hz chain and both lists of tries.
- With the settings of the console (`me_fall_step` 1/60, no block after an edge push) at 30 Hz: the same window, press at tick 25 only.
  She can meet the next wall one tick earlier, because her fall is counted in shorter steps, as on a PC at 60 Hz.
- `me_flight_a_wall_kick_lets_her_jump_in_the_air_for_one_tick_as_on_the_pc` and
  `me_edge_two_wall_kicks_and_jumps_between_the_towers_as_on_the_pc`. Two wrong programs are red in both: a `SetPhysics` that looks for
  a floor at once, and buttons that arrive one tick late.

## Limits and reuse
- Host only. The console was not asked. A frame there that takes longer than 1/30 s is one longer tick, and then the kick may end a
  tick sooner or later. Not measured.
- With the wheel on the console settings the notch after the jump can already be a wall jump, when she meets the wall in the tick of
  the jump. The PC does the same at 60 Hz.
