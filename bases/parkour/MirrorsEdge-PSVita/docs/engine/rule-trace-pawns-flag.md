---
title: A trace without the Pawns flag does not see pawns
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [a8d1c7ff]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h, src/core/me_trace.h, src/core/me_player.cpp, src/core/me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
Flight, the lift button. When a policeman stood between Faith and the button, the button did not
answer.

## Cause
`TdMove_Interact.CanDoMove` ends with `MovementTraceForBlocking`. The flags of that trace are 0x26ce,
without the Pawns flag (0x1). We kept the flags but tested every blocking actor, pawns included.

## Change
`ActorLineTrace::skip_pawns` leaves pawns out. The moves of the player and the walk test of the bots
derive it from the PC flags of each trace: `skip_pawns = !(flags & 0x1)`. Traces that carry the flag
still see pawns. A trace with only the Others flag (0x10), such as the walk test of the bots (0x1020de),
sees a pawn when its `bStationary` is set.

## Why it is safe
The flags were already those of the PC, trace by trace. Script `Trace` and the movement of a pawn do
not use this field: a policeman still blocks the way.

## Proof
- PC, `APawn::ShouldTrace` 0x00f2e070: true for flag 0x1, or for flag 0x10 when bit 0x100 of
  pawn+0x1e4 is set, else false. UE3-RE places `bStationary` there. `MovementTraceForBlocking` 0x011f97e0 passes 0x22ce, and 0x011f3f40 adds 0x400.
- PC run of `tools/pc_oracle/tapes/sp01b_lift_policeman.tape`: the press is accepted (move 39).
- Unit tests `me_flight_lift_button_works_with_a_policeman_at_it` and
  `me_sp01_bot_walk_refreshes_actor_blockers`.

## Limits and reuse
Engine rule of every UE3 game, but only the traces of the moves use it so far. The same code of the PC
(`AActor::ShouldTrace` 0x00b92180) also ignores other actors without flag 0x10. We do not apply that:
no case was compared.
