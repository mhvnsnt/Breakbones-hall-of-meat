---
title: A policeman who lands forgets the nodes he flew over
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [ba1991e3]
files: [src/core/me_path.cpp]
games: [Mirror's Edge]
---
## Problem
- After a jump a policeman kept the nodes of his route that he had flown over, and could walk back to them. His route was not
  renewed either until the move ended.

## Cause
- `TdMove_BotLanding` sets `bLandingDone` on his controller. The walk (0x01238760) never read it, so it stayed set and
  `AreFlagsOkForPathUpdate` said no.

## Change
- The next tick of the walk clears the mark and drops, from the front of the route, each node that is behind him or nearer than 200
  units, as long as he may skip it and the way to it is free (0x011EFCA0). If one was dropped, the step ends there.

## Why it is safe
- Only the script of a landing after a policeman's jump sets the mark. A walk without a jump is the same.
- **It moves the game, as on the PC**: he runs on after a jump. Runners who jump come in later chapters.

## Proof
- `me_a_policeman_who_landed_drops_the_nodes_he_passed`: red on the parent, green here. A node 300 units in front stays, one 60
  units behind goes, one that may not be skipped stays, the mark is cleared in each case.
- The rule comes from the machine code. No recording of the PC shows such a landing.

## Limits and reuse
- After the merge the code is `drop_landed_nodes` of me/bench-move, the same on the bench (case `landed_nodes`); this test runs on it.
