---
title: The sparks of a hit stand before the camera, on the side of the shot
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [d0bc9560]
files: [src/core/me_hud_sparks.h, src/core/me_hud_sparks.cpp, src/core/me_hud_effects.cpp, src/core/me_parkour.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
A hit by a bullet or by a taser made the view jerk and the colours change, but no sparks. The other parts are in
[the hit effects of the HUD](rule-hud-hit-effects.md).

## Cause
`TdHudEffectManager` keeps four emitters for these sparks. The native functions that start them (GOG 0x01262550) and move them each tick (0x01262260) were
missing.

## Change
- Birth, 0x01262550: the four emitters take turns. The particle component gets the system of the effect, is attached to
  the pawn, gets the side of the hit as `ParticleSystemRotation`, and starts.
- Place, 0x01262180: the origin that the effect names, turned about the axis of the view by the side of the hit.
- Each tick, 0x01262260: the four are placed again before the camera, in the space of the pawn, so they go with the view.
- `bEnableHitEffectParticles` of the manager turns them off, as on the PC.
- Switch: `no_hit_sparks.flag` on the card, or `ME_NO_HIT_SPARKS=1`. `boot.log` says `ME hit_sparks=1`.

## Why it is safe
Only the four emitters of the HUD are written. The other effects of the manager give the same numbers as before: `hud_effects`,
7,305 inputs, same bit for bit. Changes the game, not played yet.

## Proof
- Against MirrorsEdge.exe, 4,000 inputs each: `spark_place` same, bit for bit. `sparks_follow` same rotation, and the
  same place within 0.016 units, at places up to 30,000 units from the middle of the map. With the full 2 pi for the
  shortened one of the PC, `spark_place` differs on 3,121 inputs. Without the place of the pawn, `sparks_follow` differs on 2,997.
- `me_weapon_visual_sp00_disarm_and_fire`: five hits go round the four emitters, with the particle system of the bullet.
- Cost: two matrices, one inverse and about ten fields for each emitter that has a component. A guess of 0.05 ms a tick for the
  four, not counted and not measured.

## Limits and reuse
- The PC makes a new component when an emitter has none. Ours leaves that emitter out. No script takes the component away.
- The sparks are placed and simulated. They are seen only when the console draws particles.
