---
title: What an actor stands on hears it
kind: rule
scope: game
status: host-proven
commits: [1b53e751]
files: [src/core/natives_engine.cpp, src/core/pc_matrix.h, src/core/world.h, tools/pc_function_bench/cases_walk.py, tests/unit/test_matinee.cpp]
games: [Mirror's Edge]
---
## Problem
A scaffold that falls when she steps on it stayed where it was. Nothing told the mover that she had arrived.

## Cause
`AActor::SetBase` (0x00b94230) sends the script event `Detach` to the old base and `Attach` to the new one. `InterpActor`
passes both on to its `SeqEvent_Mover`, and Kismet starts "Pawn Attached". Ours changed the base and sent neither.

The same function has rules that ours lacked:

- An actor does not stand on something that stands on it.
- What cannot move does not stand on what can.
- World geometry (`bWorldGeometry`) keeps no list of what stands on it, and hears nothing.
- The new base gives `RelativeLocation` and `RelativeRotation`. Ours kept the old ones, and a turning mover uses them.
- With `bLockBase` the player keeps her `Floor` too (0x012b2550). Ours stored the new one.

## Change
`me_set_actor_base` follows the PC for Mirror's Edge. Its order is: strike her off the list of the old base, `Detach` while
`Base` is still the old one, the new base, the relative place, the list of the new base, `Attach`, then `BaseChange`. The
probe mask of the state can turn each event off, as on the PC. `pc_matrix.h` has the matrices of the PC for the relative place.

This changes the game. "Pawn Attached" is wired on these movers of the campaign (read in the packages):

| Level | Movers | What starts |
| --- | --- | --- |
| Stormdrain_StdP_Spt | 5 | a Matinee, the creak of the scaffold, a delay, an actor factory |
| Cranes_Plaza_Spt | 1 | a gate and a delay |
| Mall_HW | 1 | a Matinee, but the event has no originator in the package |

The packages of `Tutorial`, `Edge` and `Escape` have no `SeqEvent_Mover`, so their lifts start nothing new. Eight
`KActor` of `Edge_Pt1_Spt` and `Edge_Pt2_Spt` change `Physics` to none while a pawn stands on them and back to rigid body
after. Ours does not simulate them, so nothing moves.

## Why it is safe
The same base again leaves the function before any event. Base, none and the same base again are two changes on the PC as
well, and each is told once. The walk on the bench makes the same changes of base as the PC on 15,924 inputs.

## Proof
Four bench cases run the PC functions of the player, a policeman and a plain mover on 4,000 inputs each: base, floor, place,
rotation, lists, events, and what a script sees during each event. All are the same bit for bit. The code before was red on
2,832 of 4,000.

The unit case `matinee_me_a_pawn_on_a_mover_starts_its_kismet_event` counts the starts of a real `SeqEvent_Mover`. It was red
before. A crate on the plank starts nothing, and a plank that already moves does not start again.

Not played yet in Stormdrain or Cranes.

## Limits and reuse
The bench has no skeleton below the actor. Sockets came later, see [the actors on a bone](rule-actors-on-a-bone.md). An actor that is destroyed does not send `Detach` yet, see KNOWN_DIVERGENCES.
