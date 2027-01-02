---
title: A policeman has arrived when a colleague stands on the place, and on a slope
kind: rule
scope: game
status: host-proven
commits: [e2caff59, cdcc24bd]
files: [src/core/me_path.cpp, src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman kept walking against a colleague who already stood on his node, and could miss a node on a slope.

## Cause
`ATdBotPawn::vf_3A4` (0x012368f0), the test behind every "has he arrived":
- within 100, the place counts as reached when another policeman with no speed is within 50 of it (0x01247790). The engine asked that the
  other is *immobile*, a flag of scripted guards;
- when the height is wrong by less than twice the limit, it looks at the floor under him. On a slope (normal between
  `WalkableFloorZ` and 0.95) the limit grows with the slope, his radius and the radius of the node. The engine refused at once.

When he runs at a pawn, `APawn::vf_294` (0x00f316f0) widens the test by three margins: up, what the pawn is taller than him, plus two
jump heights while it falls; down, the same without the jump; to the side, its radius and the shorter of his melee range and 1.5 of his
radius. The engine took the whole cylinder of the pawn on all sides.

Also 0x00efaf60, the turn of his gun: exactly half a turn goes on past zero when the angle is the larger one.

## Change
`reached` is that function; `margins_of` gives its margins for a pawn. The straight walk of the path search asks the same question about colleagues.

## Why it is safe
The sweep to the floor happens only when he is over the place and at the wrong height.

## Proof
PC function bench: `reached` 590 inputs differ in the range of the game before, none after. `bot_focus` (0x011e8fe0) 8 before for the
gun, none after. `reached_pawn` 1026 before, none after.

## Limits and reuse
No whole game was played with it.
