---
title: Load particle pictures after the level pools
kind: perf
scope: game
status: proposed
commits: []
files: [src/vita/particle_residency.h, src/vita/particle_render.cpp, src/vita/scene_app.cpp, src/vita/particle_smoke.h, src/vita/particle_pictures.h, src/vita/render.h, tests/unit/test_particle_look.cpp, tests/unit/test_particle_residency.cpp, tests/tool/test_particle_residency.py]
games: [Mirror's Edge]
---
## Problem
With particles enabled the Mall could fail to open its stream pools. Admission of missing textures during drawing also read the card.

## Cause
The old path reserved 4 MiB of CDRAM for any non-empty list, plus 1 MiB for half-size smoke, before opening the level.
An LRU sorted the batches and could read one missing picture each frame.

## Change
Open and publish the level first. At load and after the render owner joins a zone publication, collect distinct
pictures from all LODs of the decoded templates. Also read the visual LODs of the loaded
`FX_ExplosionEffects.Effects` group, whose components can spawn after publication. Append their missing pictures
without changing the game's template cache. Fill unused tails of previous blocks first. Reserve at most one
additional block per publication, counting padding against the 4 MiB limit. Never move or evict a resident picture.
Each CDRAM request uses 256 KiB pages above the level's 2 MiB video reserve. Each uncached contiguous request
uses whole MiB. Try each contiguous size once per publication. When neither bank can hold the remaining chains,
reduce the request by one video page and retry. A failed transfer leaves its slot available to later files.

Recheck video memory before allocating the smoke surface. Without room above the reserve, draw smoke full size.
The Vita smoke planner reserves its scratch vectors at load and sorts by depth then original quad index.
The reference planner and the engine revision used by the cooked packages stay unchanged.

## Why it is safe
Only the owner of the idle renderer adds entries. Drawing looks them up without reading the card.
A failed allocation leaves the level pools intact. The separate W1 cache keeps its original size and eviction policy.

## Proof
Run the unit cases matching `particle_residency` and `particle_half_size_smoke` with `--no-skip`, then
`python tests/tool/test_particle_residency.py`. Check the core diff against c37ae8e18 and compare the generated
collision revision with the one in the installed packages. The smoke case compares the Vita plan to the core plan.

## Gain
Host allocation tests use the measured chain sizes. With only 2 MiB video free after the pools, the Mall's 852,224 bytes take 1 MiB of contiguous memory and smoke
stays full size. The 2 MiB remain free. Avenue's 2,108,176 bytes take 2.25 MiB of video above the reserve or
3 MiB contiguous. The 371,344-byte request takes 512 KiB of video or 1 MiB contiguous. Vita placement and frame times have not been measured.

## Limits and reuse
Particles remain **OFF by default** in `me_main.cpp`. Use `particles.flag` for controlled runs. A template decoded
between publications can still miss a picture until the next publication. The 4 MiB cap, fragmented tails and bank
availability can prevent admission. Check the wall explosion and checkpoint restores on hardware. Publication time,
actual placement and frame times have not been measured on the device.
