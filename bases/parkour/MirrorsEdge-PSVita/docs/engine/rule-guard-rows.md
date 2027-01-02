---
title: Give the rows of the renderer to the guards in the picture
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [a0933149, 607f5a54, 0f56faa31]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/scene_app.cpp, tools/me_route_people.h, tools/route_people.py, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
In the Office fight of Flight a guard in view, with no wall before him, was sometimes not drawn for up to
20 ticks. The officer with the shotgun near the end of the chapter appeared up to 27 ticks late.

## Cause
The renderer has eight rows for guards. The eight nearest took them when the list of the actors
changed, and otherwise every 300 captures. Flight has up to eleven guards in the level at a time. A guard behind the player kept his row while one in front of her had none.

The light of a row had a second fault. The renderer samples it once and keeps it while the mesh of the
row stays the same, because another level of detail is still the same person. A row that passed to
another guard with the same mesh kept the light of the first.

## Change
- `choose_rows` gives the rows. A guard in the picture comes first, the nearest before the others.
  Outside the picture a guard with a row keeps it, then come those who are not hidden, then the nearest.
- In the picture, a guard loses his row only to one who is 1.2 times nearer. Two guards at about the
  same distance do not take a row from each other in turn.
- With more guards than rows, each capture looks at the guards who have none. When one of them is in
  the picture, `share_guard_rows` chooses again and replaces only the rows that change hands.
- `take_row` tells the renderer when another guard, weapon or prop is in a row. The light is then
  sampled again.
- No distance hides a person. The first renderer left out everybody past 12,000 units, a number of our own. READ: the
  defaults of the pawns in the PC scripts set no cull distance.

## Why it is safe
Eight guards or fewer take their rows as before. `kNpcSkinBudget` is still 3 bodies per capture.
The capture writes `LastRenderTime`, which `PlayerCanSeeMe` and the choice of the enemy read. A guard who
now has a row counts as rendered. This includes a guard behind a wall: our rule is the picture without
the walls, as it was for the eight others. In the Office fight the first such tick is 1440 of seeds 1 to
3, and the game first differs at tick 1520, 5396 and 1520. On the whole Flight the first is tick 7887 to
7892, and the game differs from tick 7967, 7984 and 7980. Before these ticks nothing changes.
A new guard in view can take the skin of another for one capture, because the budget is the same.

## Proof
`ME_ROUTE_PEOPLE=FILE me_auto_player ...` writes each guard of each tick, and `tools/route_people.py` lists those
in view who are not drawn: not hidden, middle of the body in the picture, no wall before him. MEASURED on 90bd84ac
up to 12,000 units, with a complete set of characters:

| Route | Seed | Guards lost in view, before | After |
|---|---|---|---|
| Office fight, `Office_AfterCS` | 1 | 0 ticks | 0 |
| Office fight | 2 | 20 ticks, from 1792 units | 0 |
| Office fight | 3 | 15, 9 and 9 ticks, three guards, from 1838 units | 0 |
| Flight | 1 | 27 ticks, officer with the shotgun, from 5315 units | 0 |
| Flight | 2 | 25 ticks, the same officer | 0 |
| Flight | 3 | 26 ticks, the same officer | 0 |

At most six guards touch the picture at a time, so eight rows are enough on this route.

- `me_flight_a_guard_in_the_picture_always_has_a_row` places twelve guards before and behind the camera.
  Without `share_guard_rows` 6 of 8 and 2 of 4 are drawn. Without the factor 1.2 a row changes hands 20 times.
- `me_flight_a_guard_has_his_own_light` passes rows between guards with the same mesh. With the old test of the
  row, 14 bodies were drawn with the light of another guard.
- `me_story_a_far_sniper_is_drawn`: the sniper at the start of chapter 6, 150 m and more away, is drawn in 260 ticks of 260.
  With the limit he was not drawn in 1,076 ticks of 1,200. On the whole Flight the limit left out one body in 28 ticks of
  8,699, so its removal costs next to nothing there.
- `me_rows_go_to_the_guards_in_the_picture` checks the order of `choose_rows`.

Cost, MEASURED on the host in the Office fight, seeds 2 and 3: with nine guards 2,900 instructions per capture,
the counter included. The full choice took 20,500 to 24,400, in 3 captures of about 1,450 on each seed. COMPUTED for the console at
5.8 ms per million: 0.017 ms per capture, 0.14 ms for the three.

## Limits and reuse
With more than eight guards in the picture at once, one has no row and the full choice runs on each capture.
No route has shown that. Standing 40 s at 145 checkpoints of chapters 2 to 9 gave six guards in the picture at most. A stage without the bodies of `me_cook_characters --bots` reports the crew of the helicopter as lost. Cook them first.
