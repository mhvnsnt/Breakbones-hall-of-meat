---
title: Release jump once the player clears the Avenue rail
kind: rule
scope: game
status: host-proven
commits: [5c314b82]
files: [tools/routes/flight.route, tests/unit/test_route.cpp]
games: [Mirror's Edge]
---
## Problem
After a checkpoint reload at frame 8469 in Flight, the automated player timed
out on the way to the Avenue door. The rail itself was already behind her.

## Cause
The climb introduced in 53196002 kept pressing jump until the player came
within 100 units of the ground target. A fast vault put her back on the ground
at y 47439.3. The next press at y 47384 sent her over the target. She turned
back and jumped over it again.

## Change
Stop pressing jump at 380 units, between the hanging position (424 units)
and the first step on the rail (348 units). Run the rest of the way to the
same target with the original 100-unit tolerance.

## Why it is safe
The approach still requires a climb to clear the rail and a separate check
of the ground target before the door. No movement or checkpoint code changes.

## Proof
The PC recording 2026-12-22_235525_Elev_R1-St1 crosses y 47216 on foot
at z 3676.9 (tick 1251), 18.8 units from the target. On 0cb26aa7, replaying
the streaming route with a reload at frame 8469, the nearest approach was
100.69 units. With only this route edit the player walked past at z 3677.1,
19.35 units away (frame 14493), and reached Plaza at frame 16928.
The runner counts the injected reload as one unplanned death in both runs.
The test `route_flight_releases_jump_after_the_avenue_rail` reads the route
and checks its buttons. Three checks failed before the edit.

## Limits and reuse
This is route guidance for the two observed approaches, a vault and a hang.
The PC recording supplies a reference crossing, not a replay of the forced reload.
