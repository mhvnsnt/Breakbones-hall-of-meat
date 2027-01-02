---
title: How far a guard fights and the times of his bursts come from the weapon in his hand
kind: rule
scope: game
status: host-proven
commits: [3ff1cbf6, 2c2e3438]
files: [src/core/me_player.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A guard judged before he held his weapon kept the burst times of his class until his range changed.

## Cause
`SetAIFiringState` stored the range without a weapon, so the next call saw no change. The PC (`0x01236380`) stops there.

## Change
- No weapon: nothing is stored. He is judged again when he holds one.
- `GetMinCombatDistance` (`0x01236dc0`): the temporary range first, and never more than the distance he prefers.
- The weapon asks its owner if he chases her (`0x0120c890` and the four after it), not the guard who asks.
- Only `MyWeapon` counts. Without it the distance is 500.

## Why it is safe
A guard who has his weapon from his birth, the usual case, keeps the same ranges and times.

## Proof
- Function bench, seven functions, the same bits as the PC on 4,000 inputs each. Red before on 277 to 2,977 inputs.
- `me_sp01_bot_combat_distances_and_firing_state`: red with the old rule, green now.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Work for each question: one class test of the owner (COMPUTED) | +1 | not measured |

## Limits and reuse
- How often a guard is judged without a weapon in play is not measured. No whole fight was run.
