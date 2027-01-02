---
title: Measure first-person light and trace the street crowd's effect on landing
kind: rule
scope: game
status: host-proven
commits: [d44d2f012]
files: [src/core/character_light.cpp, src/vita/scene_app.cpp, src/automation/vita_route.h, tools/me_route_light.h, tests/unit/test_character_light.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp, tests/tool/test_avenue.py]
games: [Mirror's Edge]
---
## Problem
Two g25 Vita observations concerned the Avenue route. With level lighting and body shadows Faith's arm
looked dark in the picture labelled 450. Another comparison that enabled the crowd lost alignment by 1050.

## Cause
READ in the GOG executable. Both the light and shadow calls at 0x00ff46eb and 0x00ff4730 enter 0x00ff3e50.
At 0x00ff3eb6 a squared first-band luminance length below 0.00001 (float at 0x01af7a48) returns without
extracting a lamp. Our fallback projected an even sky onto a vertical lamp and removed it from the ambient.
This defect is independent of the bright sun measured at 450. The old route table queried Mesh3p again, with
a different bounce from the cached light of the arms.

READ in the same executable. The import at 0x01a8b7c8 is MSVCR80 rand. Crowd activation (0x00fbea3c),
spawn point selection (0x00fbe19b, 0x00fbe20d), actions (0x00fbc8bf, 0x00fbc9c9) and damping (0x0125ae3c)
use it. Landing recovery loads it at 0x00eff817 and calls it at 0x00eff81d and 0x00eff853. Each horizontal
impulse is `(rand / 32767 - 0.5) * GroundSpeed * 0.2`. A separate crowd generator would break that dependency.

## Change
`LightSphere::main_lamp` keeps the entire sum as residual below the PC threshold. A zero direction also
prevents the residual slope from adding a vertex lamp. The new Mesh1p row of ME_LIGHT_TABLE reads the
cached light before the secondary texture. A Vita automatic route with a pending picture and an active
player light logs `arm_light` with the picture name, world time, position and shader inputs after PictureBelow.
The shared gameplay generators, actor order and collision rules are unchanged.

## Why it is safe
The light check precedes normalization. The previous projection is unchanged above the threshold.
Reading the cached shade asks no extra rays. The Vita log is limited to automated pictures. With the crowd
setting held fixed, the host tick, camera and sampled state files matched byte for byte with both lighting
options off and both on over 1500 ticks. The final world hash was `c86038377e51d1fb`.

## Proof
MEASURED on Mac from gameplay-g27-green and again after the change. Prepend `window Avenue 50` to
`tools/routes/flight.route`, use the normal boot and collision cook, default seeds and 30 Hz. Set
ME_ROUTE_TICKS=1 and ME_LIGHT_TABLE to a private output file. Compare separate runs with ME_CROWD absent
and set to 1. ME_ROUTE_STATE_HASH=1 over the first nine seconds compares every post-tick world.
The frame column of ticks.csv is the pre-tick sample. Its tick column is the route line.

| Observation | Crowd off | Crowd on |
|---|---|---|
| Last equal post-tick hash, 264 | cf65302594448f7e | cf65302594448f7e |
| First different post-tick hash, 265 | e227813ad21237e2 | 13136928bfed1984 |
| Actors, pedestrians at frame 266 | 3634, 0 | 3635, 1 |
| CRT and script RNG states at 266 | 2701440513, 1582817619 | 1252415031, 2041050348 |
| CRT before recovery at world frame 943 | 1186533670 | 539233452 |
| Two draws for X and Y | 2043, 16648 | 22812, 27105 |
| First different velocity, frame 943 | -117.229431, 175.799179 | -25.9566307, 221.754211 |
| First different position, frame 944 | 14803.2061, 46074.8242 | 14806.249, 46076.3555 |

The tick rows matched through 942. Immediately before the two draws both runs had velocity
(-54.2077332, 174.636795, -209.798569) and GroundSpeed 720. In a temporary control run with the crowd on,
both draws still advanced the generator. Substituting just the two off values for the impulses restored all
1501 rows of ticks.csv byte for byte. World hashes still differed from 265 and the camera file from 1085.
This isolates the first movement difference. The control is absent from the game.

MEASURED at frame 450, position (10191.7441, 50359.9727, 4253.13672). The level query included a directional
sun (2.703, 2.363, 1.757) and sky (0.422, 0.418, 0.442). The cached Mesh1p shade with bounce 0.1 had
ambient (0.336090, 0.300038, 0.250904), lamp (2.586891, 2.313635, 1.840052) and direction
(0.711445, 0.433501, 0.553103), identical with people_shadows off and on. The Mesh3p row had ambient
(0.5078, 0.4383, 0.3332). The Vita body shadow pass projects NPCs onto the floor before the arms draw.

`character_light_even_sky_has_no_main_lamp_or_shadow` failed 15 checks before the change and passed after.
The landing and street damping unit cases check the shared CRT state. Set ME_ROUTE_BINARY to me_auto_player,
ME_SP01_DATA and ME_FLIGHT_STAGE to the private roots and run `python tests/tool/test_avenue.py`.
The arm case failed on the old table. Both cases pass with the new one.

## Limits and reuse
The g25 image remains unresolved. In both ordinary and snapshot host captures all 4037 upper vertices
were below the bottom plane at 450 and 451. Maximum clip Y + W was -38.6230469 and -33.8994141 respectively,
using the game view including roll. Matching frame numbers alone cannot establish the same view. The PC
roof fixture covers Edge. No matching PC Avenue capture or Vita secondary texture was measured here.
Keep the switches off pending comparison at the same pose and camera. For visual comparisons keep the
crowd fixed. The shared rand calls establish the dependency, without proving the complete PC draw order.
