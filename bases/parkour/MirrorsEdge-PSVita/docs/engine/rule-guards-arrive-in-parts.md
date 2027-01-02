---
title: Guards who come together are made over their hidden ticks
kind: rule
scope: engine
status: host-proven
commits: [2a01e4eb]
files: [src/core/ai_arrival.cpp, src/core/ai_arrival.h, src/core/kismet.cpp, src/core/kismet.h, src/core/world.cpp, src/core/world.h, src/core/linker.h, src/core/me_ai.cpp, src/core/me_ai.h, src/core/checkpoint_runtime.cpp, src/core/me_sp01.cpp, src/vita/me_main.cpp, tools/me_auto_player.cpp, tools/me_route_men.h, tools/men_compare.py, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Three factories of the Office fire in one tick. That tick makes three men and is the longest one of the fight, 92 ms on
the console. The men then stay hidden for eleven ticks.

## Cause
`SeqAct_TdActorFactory` makes the pawn, his components, his animation tree and his controller in the tick in which it
fires (PC 0x01258690). Only his setup by the template is spread over the hidden ticks (0x012588f0). The PC does the
same. This is a difference that we choose, not a fault that we repair.

## Change
`ai_arrival` is a value of the platform for each game. The program starts with 0.

| Value | Way | Switch |
|---|---|---|
| 0 | the PC: all men in one tick | |
| 1 | one man per tick, in the order of the factories. The fifth comes with the fourth | `ai_arrival_1.flag`, `ME_AI_ARRIVAL=1` |
| 2 | each man in parts as well | `ai_arrival_2.flag`, `ME_AI_ARRIVAL=2` |

- `ArrivalQueue` owns the men who are not complete, and nobody else does. A man has five parts: the object with his
  animation tree, the setup of the tree, the entry in the world with his start scripts, the controller, the setup by the
  template. `World::spawn` is now `make_actor` and `enter_actor`. Between them no list holds the man.
- `ArrivalQueue::plan` places the parts of all men of one tick. It takes the plan with the lowest worst tick. The
  costs are computed from host instructions at 6 ms per million. The men enter in the order of their factories, because
  the scripts of a squad give voices and roles by that order.
- A man who came later runs more steps of his setup per tick. The last step stays in the tick of the PC: he becomes
  visible, joins the team, gets `Initialize`, and the action counts him and fires its outputs.
- `TdAIManager` knows a guard from the tick in which the PC makes him. Its scripts share turns, news and path searches by
  the length of `AIControllers`. So a man who is still to come has an empty row there and in `PathfindingData`, and takes
  the one of his factory when he has his controller (`me_keep_guard_places`, `me_take_guard_place`).
- A weapon lives on its own while its man is hidden. One that comes late runs its timers for the ticks that it missed.
- The first thought of a guard stays in the tick of the PC. Two ways to move it were tried and left the fight different.

## Why it is safe
- The factory looks for the place in the tick in which the man enters the world.
- The action never answers before the man is complete: its count, its object variable and its outputs change in the last
  step, as on the PC.
- What can end a wave asks the queue: a level that leaves, a respawn, a disabled action, a restored checkpoint. A man in
  the world is destroyed, one outside it is given to the collection of destroyed actors.
- `checkpoint_stores_actors` is a question that the game answers. Mirror's Edge stores the name of a checkpoint and no
  actor, so nothing happens there. A game that stores actors gets complete men first, in that tick.
- A recycled man, a helicopter and a factory of another kind keep their way.
- All native readers of `AIControllers` skip an empty row. The one script that calls through the row of a hidden guard,
  `NotifyNewPlayerNavigationPoint`, does nothing for a guard who is not advancing.

## Proof
- `ai_arrival_plan_keeps_the_order_and_the_worst_tick_low`: one to eight men.
- `me_flight_men_of_one_tick_are_made_apart_and_appear_together`: one, four and eight factories of the Plaza with each
  value. Same men, places and tick of appearance, and in each tick the same turn and the same number of guards in the
  manager. The fields of the pawn, his controller, his weapon and his inventory, with all that is in their lists, and the
  whole animation tree are those of value 0 in that tick, except times of creation and random numbers. The scripts draw
  the rate of three timers of the controller, 0.1 + 0.1 * FRand() or 0.2 + 0.2 * FRand(): the case accepts a rate inside
  that range only.
- `me_flight_a_late_guard_takes_his_place_in_both_lists`: a guard who comes while others before and after him are still
  to come.
- `me_flight_arrival_in_parts_ends_as_on_the_pc`: a death, a level that leaves, a disabled action, a checkpoint and a
  collection, at each of the first twelve ticks. As many men are seen as with value 0, and none is left outside the world.
- Exact test, 24 December: `stay.route` of the lane, 2188 ticks of the Office fight, seeds 1 to 3, the men's own draws from
  their own random stream. Value 1 against value 0: no visible difference in place, speed, ammunition or health of any
  man. Value 2: none on seed 1, the first one at tick 1811 and 1902 on seeds 2 and 3, one shot. With an own random stream
  for each actor value 2 has none either on the three seeds.
- The fight as a whole, 24 December: seeds 517 to 882, read once, against a rule written before they were run. Value 2
  against value 0, 366 pairs, 95 % intervals. Health that the player lost 14 s after the wave: +0.8 of 124.5
  (-7.4 to +9.0). After 16 s: +1.8 of 292.6 (-9.6 to +13.1). One hit takes 17. First shot of the three men, in ticks:
  -3.5 (-27.5 to +12), -4.5 (-15 to +5), -9 (-30 to +6). The share of fights in which each man shoots first moves by
  +0.05, -0.04 and 0.00, and each 99 % interval holds 0.
- Enemy list of the player at the twelve starts of Flight, each with two deaths: the same men in each tick, and the same
  ones flagged as seen. In the Office the order differs from tick 37 to 151, until the first death.
- Guards in view during the hidden ticks, seeds 1 to 3: none is skinned later or less often than with value 0.
- Switch off, against the program before the change: the whole world is the same at ticks 300, 1441 and 2180 of
  `stay.route`, seeds 1 to 3, and at ticks 600 and 2000 of `flight-office-deaths.route`, times of creation included. The
  hash of all actors is the same in all 20531 ticks.
- Six faults, each seen by a case: a wrong row in the second list, no empty rows, a late weapon without its ticks, timers
  2.5 times too slow, a respawn and a leaving level that forget the men who are still made.

### What still differs with value 2
Found with `tools/world_pairs.py` (branch me/state-pairs) after the appearance of a wave of three.

| Object and property | Difference | Why |
|---|---|---|
| list of the actors | the weapons of the first two men stand 16 and 8 places earlier, each with its three `TdEmitter` | the PC makes all men, then their weapons |
| `TdAimBot.CurrentLocation`, `CurrentX`, `CurrentY`; `TdBotPawn.Timers` (`StartNewBurst`), `LastFiringFlashLocation`; `TdWeapon.PendingImpacts`; `TdAIManager.Bursts` | other random numbers | two actors who draw in one tick swap their draws |
| `TdBotPawn.LastRenderTime` of an older guard | up to 5 ticks | our renderer has ten rows for people, and hidden men take some. The older guard loses his later than with value 0 |
| `TdPlayerController.LocalEnemies`, `NextLocalEnemyToCheckLOS` | the same men in another order. In 4, 52 and 12 of 2188 ticks another man is flagged as seen | follows from the row above, one man is tested per tick |
| `CreationTime`, `SpawnTime`, `NetUpdateTime`, `noise1time` | 109 to 119 values | the man was made in another tick |
| men who are still hidden | 26 rows of a man and a tick | that is the change |

## Gain
Host: million instructions, Office fight, median of seeds 1 to 3. The factories fire in tick 1428, the men appear in 1439.

| Tick | 1428 | 1429 | 1430 | 1431 | 1432 | 1433 | 1434 | 1435 | 1436 | 1437 | 1438 | 1439 | 1440 | 1441 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 0 | 12.10 | 2.66 | 2.19 | 4.75 | 2.41 | 2.28 | 2.53 | 2.58 | 2.15 | 2.44 | 2.31 | 4.68 | 4.99 | 3.41 |
| 2 | 5.11 | 4.18 | 4.41 | 3.76 | 3.99 | 4.06 | 3.48 | 3.75 | 4.43 | 2.92 | 3.70 | 4.84 | 5.14 | 3.59 |

Value 1, measured earlier on `fight.route`: 6.59 in tick 1428 against 12.49 with value 0.

Vita: not measured yet.

## Limits and reuse
- Tests against the PC run with value 0. With another value the random numbers come in another order, so the fight after
  the first wave is another one, as with another seed.
- Four men put 13.5 ms in the worst tick by the plan, five 20 ms. The costs in
  `ai_arrival.cpp` are fixed: compare them with the `spawn_cost` lines of a trial program.
