---
title: Change zone without opening a file
kind: perf
scope: engine
status: vita-measured
commits: [13471e78]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/scene_app.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
On the Vita, the publication that changes the zone of Flight from E3 to E4 took 212.0 and 231.7 ms
(`stream_publish ... wait_ms`, two passes of the build e1530d98). The ten other publications of the
same passes took 8.1 to 17.6 ms. The frame lasted 305 and 333 ms.

## Cause
`commit_zone_swap` opened the scene file of the new zone and read `scene.meta` on the game thread. In the
same call `Resident::update` had just started the read of the next level. An open that
waits behind those requests would explain the time. The host counts 7.0 to 7.3 million instructions for the
whole publication, about 34 ms of Vita time by the lane's fit, so about 180 ms are waiting. That the two
opens hold this wait is deduced. The `files_ms` column below measures it.

The commit also resolved every mover on a copy of the binding plan and dropped the copy. The view of the
same frame resolved them all again.

## Change
The boot looks for the scene file and the texture directory of every zone once. The commit uses that answer.
It opens the files only for a zone that the boot did not find, and then it reports the same error as before.
The commit binds the plan of the caller, so the view after it uses the bound pass.
`stream_publish_parts` logs the time of the resident update, the bind, the commit, and the file check alone.

## Why it is safe
The stage does not change while the game runs. A stage changed after boot would show at the next open of the
missing file, not at the commit. No tick runs between the commit and the view, and the bound pass still falls
back to a full resolution when the actor list or the linker changed.

## Proof
`me_sp01_vita_flight_office` takes the scene folder of the new zone away between the boot and the commit.
The commit must succeed and leave the plan bound. Both checks fail with `ME_ZONE_COMMIT_SLOW=1`.
The whole Flight route, seeds 1 to 3, with and without the switch: the same state hash on 18,074, 18,011 and
17,962 ticks (`route_cost.py same`), all three pass. The player of this route binds a plan of its own, so the
route covers the file check. The unit test covers the bound plan.

## Gain
| Scene | Host | Vita |
| --- | --- | --- |
| Flight, E3 to E4 | not visible, the host does not wait | `files_ms` 88.4 and 112.9 to 0.02 and 0.02 |

Vita, Office_AfterCS, 23 December, two launches per arm (971e7267, with and without `zone_commit_slow.flag`), in ms. The spread is the larger
difference between the two launches of one arm.

| Zone change, one per launch | Old | New | Change | Spread |
| --- | --- | --- | --- | --- |
| `files_ms` | 88.4, 112.9 | 0.02, 0.02 | -100.6 | 24.4 |
| `commit_ms` | 101.9, 125.5 | 52.5, 32.1 | -71.4 | 23.6 |
| `wait_ms` of the publication | 184.4, 228.7 | 116.6, 141.3 | -77.6 | 44.3, not proven |
| The frame | 281, 332 | 199, 239 | -87.5 | 51, not proven |

So the two opens do hold most of the commit. The commit falls by less than the files took: about 30 ms of waiting moved elsewhere in it.
The rest of the frame is the bind (63 to 108 ms, in both arms), and that is the next thing to cut. Nothing else in the Office moved: tick median +0.13 (0.35),
p90 -0.35 (0.54), 9.8 to 10.9 % of the time under 20 FPS in both arms.

## Limits and reuse
`zone_commit_slow.flag` on the Vita, `ME_ZONE_COMMIT_SLOW` on the host, bring back the old path. Compare
`stream_publish_parts` of the zone change with and without the flag. If `files_ms` with the flag is small, the
wait is elsewhere and this page is wrong about the cause. Any other open on the game thread during play has the
same risk.
