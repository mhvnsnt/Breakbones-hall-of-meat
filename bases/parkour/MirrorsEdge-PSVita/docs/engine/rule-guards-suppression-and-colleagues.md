---
title: Suppression fire on the move, and a colleague in the line of fire
kind: rule
scope: game
status: host-proven
commits: [17d8815d]
files: [src/core/me_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Two small rules of the guns of the policemen were not those of the PC.

## Cause
- `OkToLaySuppressionFire` (0x011e9f80): a policeman on his way (latent action 501 or 503) lays suppression fire at a walk only,
  `CurrentWalkingState` 2. The test was absent.
- `GetBlockingPawn` (0x01246e00): the side to step to comes from the last of the two heights of the colleague that is in the way.
  The engine always took the eyes. A `TdAI_Riot` nearer than 200 is never in the way, and neither is a controller without a pawn.

## Change
`suppression` and `blocking_pawn` follow the PC. The PC asks if the *manager* is a riot policeman, which it never is, so its rule for
the riot squad counts for every policeman, the riot squad included.

## Why it is safe
One read of the latent action once all other tests have passed, one class test for each colleague.

## Proof
PC function bench: `suppression` 287 inputs differ in the range of the game before, none after. `blocking_pawn` 176 before, none
after. `fire_condition` (0x011ea200), which calls the first, 61 before, none after.

## Limits and reuse
Suppression fire exists for the templates Support and Gunner alone, so not in chapters 0 and 1. No whole game was played with it.
