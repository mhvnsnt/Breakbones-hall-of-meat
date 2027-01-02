---
title: A factory sets its policeman up over eleven hidden ticks
kind: rule
scope: game
status: host-proven
commits: [e0f10dbf, e3508bf44]
files: [src/core/kismet.cpp, src/core/world.cpp, src/core/animtree.cpp, src/core/me_ai.cpp, src/core/me_sp01.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Plaza, end of chapter 1. The player comes out of the corner and stands still. On the PC the first
policeman is already standing there and can fire 4.30 s after his factory starts (seeds 1, 42, 100). Here
he was still walking, and the first shot came after 5.6 s in 15 seeds of 18.

## Cause
The first difference in time is the first spawn. Factories 4 and 5 of `Escape_St1-Plaza_Spt`, 30 Hz:

| | PC | Before |
|---|---|---|
| First spawn point after Continue | first of the list, (4884.82, 63343.12) | second, (4475, 63451) |
| Height at creation | 925.00 and 525.00 | 884.15 and 484.15 |
| Hidden and still after creation | 11 ticks | 0 |
| From one policeman to the next | 28 ticks | 17 ticks |

1. **Order.** `LastSpawnIdx` is -1 in the level and the script `Reset` writes 0. On the PC, Continue opens a
   new map and resets nothing. Our Continue ran `ResetLevel` on levels that had just arrived.
2. **Setup.** `SeqAct_TdActorFactory` (creation 0x01258690) does not finish the policeman. It hides him, sets
   `bStasis` and `bInitializing`, and 0x012588f0 then runs one step per tick from `DeferState`. We ran every
   step at once.
3. **Height.** `UWorld::SpawnActor` 0x00c156a0 fits an actor that collides with the world into free space
   (FindSpot 0x00c14ea0) with the cylinder of its class. A path node is at the height of the scout.

## Change
- `Kismet::actor_factory_update` runs `td_defer_step` once per tick while `DeferState` is not 0, before the
  delay of the next policeman (PC 0x0125b6ee). States: 1 `SetupTemplate` of the pawn, one phase per tick;
  2 speeds of the template; 3 `SetupTemplate` of the controller; 4 ammunition to drop; 5 team, `Initialize`,
  visible again. Only then do the count, the variable and the output links of the action change
  (`actor_factory_publish`).
- `World::bot_in_setup`: the actor tick, the controller tick and the animation leave such a pawn alone, as
  `AActor::Tick` 0x00b56be0 and `AController::Tick` 0x00b518d5 do through 0x01232650.
- `TdAnimNodeSequence.UpdateBaseSpeed` (0x012103a0) was missing. Step 2 calls it: node types 8 and 9 take the
  walk and run speeds of the pawn.
- `actor_test_spot` places a policeman before the spawn. With no room, the factory tries the next point.
- `Kismet::leave_new_levels_out`: on Continue, `ResetLevel` leaves out the sequences of levels that have not
  ticked yet. After a death the script levels are loaded again and the reset does reach them, as on the PC:
  the order is then second, third, first on both sides.

## Why it is safe
- The deferred path is only for `SeqAct_TdActorFactory` with a template and a controller. A recycled pawn, a
  helicopter and any other factory keep their path.
- A respawn during a setup is covered: the reload removes the action, and a kept level forgets the setup when
  its pawn is gone.
- No delay, distance or accuracy was tuned. The eleven ticks come from the number of phases.

## Proof
- `me_flight_plaza_first_wave_spawns_as_on_the_pc` checks order, positions, 28 ticks and 11 hidden ticks, in
  the first life and after a death. It fails without the change on each of them.
- PC: private recorder, `01bPlaza_Tunnels`, 30 and 60 Hz, first and second life. The eleven ticks are the same
  at both rates. At 30 Hz our factory 4 creates at frames 36, 64, 92 and shows at 47, 75, 103, like the PC.
- First wave, 30 Hz, seconds after factory 4 starts. PC seeds 1, 7, 42, 100, 2026. Ours: 18 seeds, those five
  included, with the pad left alone for 28 frames as the PC recorder does.

| | PC, 5 seeds | Before, 18 | After, 18 |
|---|---|---|---|
| First shot | 4.30 three times, 5.77 twice | 4.60 to 6.40 | 4.17 to 5.90 |
| Seeds with a first shot before 4.7 s | 3 of 5 | 3 of 18 | 12 of 18 |
| First policeman stands | 3.20 | 4.50 (first), 21.87 (at that point) | 3.03 |
| Shots in the first 10 s | 8 to 12 | 6 to 15 | 7 to 13 |
| First melee hit, mean | 32.7 (32.1 to 33.5) | 32.5 (30.3 to 37.8) | 33.5 (31.4 to 36.3) |
| Death, mean | 36.0 (three seeds recorded) | 37.3 | 38.6 |

  Early or late is a draw of the random stream on the PC too.
- Second fight, the ambush before the lift, from `Chase_SolarPanels`. Ticks from creation to visible, then to
  the first shot: PC 11 and 14 (seeds 1 and 7), before 0 and 35, after 11 and 14.
- Every spawn point of the factories met on the Flight route has room: 60 of 60.
- The Flight route from Start to Plaza passes `tools/flight_check.py` before and after, with the same enemies at
  every checkpoint. The player is at the same place until frame 9292, then fights differ: Plaza at 16546 instead
  of 16472. The largest part is the ambush, where the player is hit at another place. From that checkpoint alone the player
  dies in 2 seeds of 2 on the PC, in 2 of 3 before and in 2 of 3 after.
- Full unit suite: 7 failures, the same 7 as without the change. 22 cases waited a fixed number of ticks for a
  policeman and now wait for his setup. Two audio cases met another random wave.

## Limits and reuse
- With this change alone the second attack stayed 3,500 units away and the player died 2.6 s later than on the PC. Done
  since, in this order: `rule-combat-distances`, `rule-paths-between-level-parts`, `rule-bot-start-stop`,
  `rule-clip-restart-on-relevance`, and the line trace of `rule-static-mesh-simple-collision`. All together, five seeds,
  30 Hz, the player looking the way the one of the PC looks:

| | PC | With all of them |
|---|---|---|
| Policemen 1 and 2, closest approach | 403 to 1763 | 61 to 407 |
| Policeman 3, closest approach | 6283 | 6280 |
| First melee hit, frame | 999 to 1041 | 1032 to 1070 |
| Death, frame | 1108 to 1125 (three of five recordings last long enough) | 1182 to 1220 |

  The last hits differed then: ours gave a fourth blow where the PC policemen shot at close range. Measured again on
  25 Dec 2026, after `rule-clip-carries-her` (same route, `ME_ROUTE_PC_STICK=1`, `ME_ROUTE_SEED`): no difference is left
  in the kind of the hits.

| | PC, 5 seeds | Ours, 23 seeds |
|---|---|---|
| First blow, frame | 999 to 1041, mean 1018 | 961 to 1029, mean 993 |
| Ticks between the first two blows | 50 to 54 | 50 to 54 |
| Runs with a shot at close range (17 points) | 3 | 18 |
| Runs with four blows | 2 | 1 |
| Death, frame | 1108 to 1125 (3 runs) | 1048 to 1111 (14 runs) |

  The first blow comes 25 ticks earlier in the mean. Cause not known.
- The look matters: a policeman who is looked at walks (`UpdateWalking`). With the player looking elsewhere the first
  blow came 5 s late, a fault of the test and not of the game.
- The gunners of the ambush helicopter see the player and shoot on the PC. Here they never do.
- `PS_Random` shuffles the linked places before each creation, then takes the first (PC 0x0125b7d9 for the policemen,
  0x00e08799 for the base): `me_flight_factory_that_chooses_by_chance_shuffles_its_places`. The game uses it for five groups
  of the convoy (chapter 8) and two of the pursuit (chapter 6). The draws are the ones of our own seed, not of the PC.
  READ at 0x01258690: a place that `SpawnActor` refuses is passed over, and the next place of the same order is tried in the same
  tick. The case wants a man at the first place, or at a later one when another man stands on each place before it.
- `bCheckSpawnCollision` is not implemented. The PC action stays active until its dead reach
  `SpawnCount`; ours ends with the last spawn. `bForceStasis` does not stop a policeman here.
- A script `Spawn` asks FindSpot too, see [the spawn rule](rule-spawn-in-free-space.md).
- For another game, look for a factory action with a `DeferState`. The number of ticks depends on the phases of
  its `SetupTemplate`.
