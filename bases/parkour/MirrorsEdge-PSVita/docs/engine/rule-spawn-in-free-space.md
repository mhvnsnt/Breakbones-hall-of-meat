---
title: An actor is fitted in the world at its spawn point
kind: rule
scope: engine
status: host-proven
commits: [88549c5f, c93e0a25, a66a402f]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h, src/core/kismet.cpp, src/core/natives_engine.cpp, src/core/world.cpp, src/core/world.h, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The officers of Flight E7 had their feet in the ground until their first jump: centre at z 1348.2, 1389.0 on the PC.

## Cause
1. `UWorld::SpawnActor` (PC 0x00c156a0, call at 0x00c15774) asks `FindSpot` 0x00c14ea0 for free space with the cylinder
   of the new actor. The factory here used the raw spawn point. Most points are path nodes, at the height of the scout,
   43 units too low for a policeman (half height 90). The points of the class `TdCopSpawnMarker` are already right.
   A script `Spawn` did not ask either. The player starts at a checkpoint in this way, and most checkpoints of chapters 2
   to 9 are about 40 units too low. She stood in the floor and only the inner side of its hull held her.
2. `FindSpot` and its helper 0x00c14a90 trace with 0x2086: no bit forces the triangles, so a mesh answers with its simple
   shape. `find_destination_spot` asked for both shapes. A contact with the triangles is pulled back by 4 units and one
   with a simple shape by 1, so 11 of 108 answers were 3 units too high.
3. After the actor is made, placed in its zone and has run `PreBeginPlay`, `SpawnActor` asks `CheckEncroachment` 0x00c12f50 at
   the place where it is (0x00c1596b..0x00c159c5), and destroys an actor that stands in another. We did not ask. Policemen
   whose factories share a point were born inside each other: 22 of 96 at two starts of chapter 8.

## Change
- `Kismet::factory_create_actor` calls `actor_test_spot` for a policeman before the spawn. With no room it refuses the
  point, as `SpawnActor` does.
- `n_Spawn` does the same for an actor that collides with the world, unless the script passes `bNoCollisionFail`
  (0x00c1574b..0x00c1578e).
- `find_destination_spot` sets `simple_line` and `simple_box` in Mirror's Edge, unless the actor asks for complex
  collision.
- `World::enter_actor` asks the question of a move, `actor_destination_encroached`, between `PreBeginPlay` and `BeginPlay`,
  for every actor, and destroys the one that is refused. Its caller gets no actor, as on the PC, and a factory tries again.
  An actor without collision passes at once. `spawn(..., anywhere)` is `bNoCollisionFail`: `n_Spawn` hands on what the script gave.
  `DW_HOST_TRACE=1` prints a line `Refused` with the actor and its class.
- A factory of policemen asks before it makes the man: `actor_birth_refused`, the same question for the default object of
  his class. On the PC he is made and destroyed again in each tick until the place is free. A man costs 17 to 25 ms on the Vita
  (`spawn_cost`, trial 12), and in Flight one waits for 54 ticks.

- What a factory does after a refusal, READ at 0x01258690: the next of its places in the same tick, in the order that it has. With no
  place left it waits for `SpawnDelay`. Ours already did this for a place without room.

## Why it is safe
The search returns the point unchanged when it is free, so a policeman on a marker does not move. The x and y of the
spawn points do not change in any zone. `SetLocation` and teleports share the search and now follow the same rule.

## Proof
A private recorder called `FindSpot` in the PC game (GOG 41238) at five checkpoints, for every spawn point of the loaded
policeman factories: 108 answers, 72 different points, E3 to E8. The port gives the same place for all, within 0.01.

| Checkpoint | Points | Rise of 43 | Other |
|---|---|---|---|
| Office_AfterCS (E3) | 21 | 17 | 4 at 0 |
| After_Office (E4) | 21 | 18 | 3 at 0 |
| Chase_SolarPanels (E6) | 16 | 9 | 3 at 47, 4 at 0 |
| Elev_R1-St1 (E7) | 26 | 22 | 4 at 0 |
| Plaza (E8) | 18 | 15 | 3 at 0 |

- `me_flight_spawn_points_*` checks these values. `me_flight_officers_of_the_avenue_are_born_on_the_floor` checks the
  points of E7, then starts its factories and checks the 25 officers.
- `me_campaign_checkpoint_spawns_her_on_the_floor` starts at four checkpoints of chapters 2, 3 and 5 and wants her
  standing at the height of the floor. Before, a start at `SP03_Plaza_01` fell to its death again and again.
- The 159 checkpoints of chapters 2 to 9, 3 s each: nobody starts lower than before except `Scraper_Start` of chapter 9.
- `me_story_nobody_is_born_inside_another`, chapter 8, trigger `Trigger_0` of `Convoy_Mall_Spt`, six seeds: `CP_Vent` 9 of 48
  men inside another before and 0 of 48 after, `Atrium_soft_cp` 13 of 48 before and 0 of 48 after. As many men are born.
- The PC makes a man wait too, MEASURED: `PathNode_92` of `Escape_R1_Spt`, a wave of two with that one place. In a whole
  Flight played on the PC the second man comes 69 ticks after the first (62 ticks per second). The two men of the wave
  before, with two places, come 12 ticks apart. From the appearance of the first man to the birth of the second: PC 0.94 s,
  ours 0.90 s. Ours refuses at 27 ticks, twice in each.
- The size of the check, MEASURED on the PC: refused with the first man 59.6 away, and at the lift doors of E6 two men are
  made in one tick 60.9 apart. Ours lets him in over 60, and makes the three men of the lift in one tick at the same places.
- Whole plays on the host, the same program with the question and without it, state compared in each tick. Flight: 16,475 ticks,
  passes in both, equal until the first refusal at line 12,150, then one man (`SeqAct_TdActorFactory_7` of `Escape_R1_Spt`) waits
  for 54 ticks. Edge: nobody refused, 11,364 equal ticks; both plays end there with the death limit of the route. Tutorial:
  passes, nobody refused. Chapter 2, seeds 1 and 6: passes, nobody refused.

## Limits and reuse
- An encroacher (a rigid body or a mover) first tries to push the other away on the PC (from 0x00c13207). Ours does not at birth.
- `CheckEncroachment` also gives the touches of actors with `bTouchNotify`. Ours does not at birth.
- The error was the same in every zone: the policemen of E3, E4, E6 and E8 who start on a path node also rise by 40
  units at birth, as on the PC. Before, they stood on the floor after their first jump or step.
- The points of the checkpoint `Chase` (E5) were all answered at the checkpoints beside it.
- Not checked on the console.
