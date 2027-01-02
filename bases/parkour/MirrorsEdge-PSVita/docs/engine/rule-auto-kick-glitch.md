---
title: An assist that presses the jump of the kick glitch for a player who holds the button
kind: rule
scope: game
status: host-proven
commits: [14f380a2]
files: [src/core/me_parkour.cpp, src/core/me_parkour.h, src/vita/me_main.cpp, tools/me_auto_player.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The jump after a wall kick must be pressed in one tick ([the rule](rule-wall-kick-jump-in-the-air.md)). On the PC a notch of the
mouse wheel makes that easy. The Vita has no wheel, and a button must hit a frame of 33 ms.

## Cause
A held button is not a press. The game asks for a press, and that stays so.

## Change
An assist, off by default. The file `auto_kick_glitch.flag` in the data folder of the game turns it on, `ME_AUTO_KICK_GLITCH` does it for
the automatic player on the host. There is no row in the options menu.

`MeParkourInput::press_after_kick` runs before the buttons of a tick are read. It sends one press and one release of jump, as a notch
of the wheel does, when all of this is true:

- the last tick was in the wall kick (move 62) and this one finds her in the walk (1),
- her physics is walking and she has no base,
- the jump button (L1 in the standard layout) was down before and is still down.

No rule, no window and no speed changes. At any other moment a held button stays a held button.

At the button: hold jump from the first jump through all the kicks. There is no need to let go between two kicks. The player still
has to kick on the wall and to look at the next one. Who lets go of jump during the kick falls, as without the assist.

## Why it is safe
Off, the function is not called. On, it needs move 62 one tick earlier, so it cannot press twice for one kick, and it gives no
press in the ticks after the jump. That matters with the settings of the console, where she can meet the next wall in the tick of the
jump. A second press there would be a wall jump.

## Proof
MEASURED on the host, 25 Dec 2026.

- Off: the recordings cc30, cc60, kg1 and kg2 of the PC give the same bytes as the code before.
- `me_flight_auto_kick_glitch_presses_a_held_jump_in_the_one_tick`: one kick with the settings of the console at 30 Hz, once with even
  frames and in 12 random orders of frames of 33, 34, 50 and 67 ms. With jump held, one jump with the assist and none without it. Place
  and speed are the same as with a press in the right tick. No jump when the button is let go, no wall jump.
- `me_edge_auto_kick_glitch_chains_with_the_jump_held`: between the glass towers of The Edge, jump held all the time. Four kicks and four
  jumps with even frames and the settings of the PC, two with those of the console. With uneven frames two to four. No wall jump in any run.
  Without the assist never a jump.
- Two wrong programs. A press one tick late: red in both cases. A press in every tick from the kick on: the case with one kick stays green,
  the chain is red in all eight runs, with one wall jump in each.

What an uneven frame does to the window, with or without the assist: it is still one tick, so it is as long as that one frame, 33 ms to
67 ms. A dropped frame there makes it longer. It also moves it: the walk came 833 to 888 ms after the kick. By hand that is a harder target.
The assist looks at her state and not at a clock, so it hit in all 13 orders.

## Limits and reuse
- Host only. Nobody has played it, and the Vita program was not linked with it here.
- The assist gives the jump, not the chain. Where the walls end or her way misses the next one, the chain ends.
- It is no part of the PC game. A comparison with the PC or a run for time must have it off. The log line `ME auto_kick_glitch=` says it.
