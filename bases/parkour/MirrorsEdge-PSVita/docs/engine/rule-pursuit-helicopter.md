---
title: A pursuit helicopter can change its target between air nodes
kind: rule
scope: game
status: host-proven
commits: [6e8c515b, 289cbdc8, 83b09d42, ecdc247f, d1347786, 64585450, ac148c8c, 20c2dc0a, 470e48f3, 40c786ac, e717bb3c, 544f3562, 0238d8a9, f0e5237d]
files: [src/core/me_helicopter.cpp, src/core/me_helicopter_route.cpp, src/core/me_ai.cpp, src/core/me_path.cpp, src/core/natives_engine.cpp, src/core/world.cpp, src/core/kismet.cpp, tools/me_route_aircraft.h, tests/unit/test_me_helicopter.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The pursuit helicopter could stay between the roofs for the rest of the chase after the pilot changed targets.
An aircraft could also appear stationary when the body and its gunners were drawn at the last skin position.

## Cause
The script sets PHYS_None. The PC pilot sees the player in a native tick (GOG 41238, 012300D0), and
`moveToward` advances the wanted position along the air route (0122F8A0). The aircraft moves in
`TickSpecial` (0122FB80). A walking controller's reach tests and a straight move miss these steps.

Two failures remained after implementing flight. The abort handler called `RouteCache_Empty`, which
only queried the array here. Once that was corrected, the pilot could still be more than 1,200 units
from every volume node. The last search in 00FB2340 starts at 00FB2EE8. Check the instructions there
even if a decompiler marks the block unreachable.

## Change
Release the controller's route array (00FA93B0, exec 00ADAF80). For a flyer, search the air links
that fit the pawn and allow flying. If the nearby nodes fail, project the aircraft onto a nearby
path. When the projection is reachable, place a temporary anchor with links to both ends (00FB1EA0).
Keep the anchor while a controller uses it as an anchor, a move target or the start of its path.
Release it after the last user leaves (00FB1DA0).

The flight step (01230990) brakes lateral motion, approaches the wanted position and turns a door
towards the target. On station it damps the velocity and adds drift. Move hard-attached gunners
after the turn. See [the drawing rule](rule-list-every-animated-actor.md) for the aircraft body,
crew and transform between skin updates, and [the native report](rule-name-missing-native-ticks.md)
for partial implementations.

The flight and the way keep the order and the rounding of the PC sums (0238d8a9). So does the time that a way may take
(01024020, f0e5237d): the length is summed in double, and the half second and the two seconds are added one after the other. Before, the
last bit of that time could differ.

## Why it is safe
Only the helicopter uses the air search. The cache release applies to every controller that calls
the native. The anchor owns its temporary links. Each endpoint and array insertion reports its
object reference for streaming. Flight waits for an enemy and still uses checked placement.
The level departure test covers the factory's aircraft and team independently of flight.

## Proof
Bench case `helicopter_time` (01024020): 3,000 random ways, speeds and turns, the same bits.

The four `me_helicopter_` tests compare 36 states with the emulated PC routine, up to 240 steps.
Disabling translation fails all four. In `me_flight_helicopter_changes_its_mind_far_from_every_node`
the test moves the player between two positions and aborts moves at speed. It measures the longest
run below 150 units/s more than 1,200 units from every volume node over 2,400 ticks.

| Host core | Aborted moves | Routes retained | Longest rest in ticks |
|---|---:|---:|---:|
| 20c2dc0a | 1 | 1 | 2,147 |
| Cache release alone | 1 | 0 | 2,149 |
| Cache release and anchor | 16 | 0 | 17 |

On 64585450, releasing the script level left one aircraft, two pawns, two controllers and one team
in `me_sp01_kismet_ai_flight_level_takes_its_helicopter_and_bots`.
On the detached trial of the lane on 0cb26aa7, that test passed. The two rooftop escape cases
also passed on separate fresh cooks of the target and the trial.

Run `me_auto_player` with `ME_ROUTE_AIRCRAFT=1` and `ME_ROUTE_SEED` from 1 to 4, once from Start
and once from Avenue, with the target's Flight route. In 24,018 aircraft samples none were both
below 150 units/s and over 1,200 units from the nearest volume node. Seven runs reached Plaza.
In Start 2 the player caught a ledge at Avenue while no aircraft was present. A separate replay
with the preceding climb tolerance widened from 100 to 125 reached Plaza with no aircraft hang.
The route change was confined to the replay.

Compare the midpoint of the two gunner seats with the PC recordings, sampling the PC paths every
four frames and the host every eight. The path column is the median distance to the nearest sampled
PC point, in game units. Round counts are per run. Different run lengths affect those counts.

| Segment | Host rounds | PC rounds | Host path error |
|---|---:|---:|---:|
| Chase | 186–222 | 115–215 | 46 |
| SoftLanding | 65–72 | 115 | 75 |
| SolarPanels | 60–80 | 58–74 | 34–35 |
| Avenue resume | 28–41 | 0–77 | 63–71 |
| Plaza position replay | 31–32 | 26–32 | 99–112 |

The Avenue flight is recorded under Elev_R1-St1 on PC. The route ends before the Plaza aircraft
appears. For the last row only, drive the player's position and velocity at 30 Hz from two recorded
PC trajectories after a Plaza resume. The aircraft flies under its own controller. This measures a
response to the recorded player and does not qualify navigation by the player.

Chase median speed was 473 units/s against 422 and 589 on PC. Median player distance was 3,315
against 2,639 and 3,625. Height above the player was 1,316 against 601 and 1,523. On SolarPanels
the aircraft spent longer hovering, with median speed 50 against 148–338. The eight original host
runs counted 1,633 gunner rounds and the eight PC recordings 926. No health loss coincided with
a firing tick in either set. This test cannot attribute delayed damage to a particular weapon.

### Firing rate

Use each PC tick's delta and 1/30 s per host tick. Count ammunition decreases smaller than 20
rounds, separately for each recorded PC gunner and across the host crew. The FN Minimi's
WeaponRange is 20,000 units. The firing check at 011EA200 uses that value. CombatRange_Max is
15,000 and FallOffDistance is 6,000. Count time with at least one gunner in weapon range of
the player. Use the same PC seat validation as for the path comparison and the recorded position
for a single gunner. Reconstruct the second host seat by reflecting the first across the midpoint.
This measures proximity, including time when the target is out of sight or outside the door arc.

Each PC column below is one recording in acquisition order. Entries are rounds per second.
A dash means no sample. The Avenue row includes the brief transition from SolarPanels.
Tunnels recorded no rounds in either set.

| Segment | PC 1 | PC 2 | PC 3 | PC 4 | PC 5 | PC 6 | PC 7 | PC 8 | Host range |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Chase | 3.797 | - | - | - | - | - | 4.367 | - | 3.160 to 3.771 |
| SoftLanding | 2.445 | - | - | - | - | - | - | - | 1.724 to 1.910 |
| SolarPanels | 2.024 | - | - | - | 1.136 | 1.495 | - | - | 1.541 to 2.048 |
| Avenue | 0 | 0 | 2.061 | 2.322 | - | - | - | 1.652 | 0 to 1.141 |
| Plaza position replay | - | 1.403 | - | 1.699 | - | - | - | 0.850 | 0.855 to 2.197 |

The four Avenue resumes alone gave 0.920, 0.776, 1.084 and 1.141. Through Tunnels the host
counted 1,633 rounds in 800.60 s and PC counted 837 in 401.76 s, or 2.040 and 2.083 per second.
The other 89 PC rounds were in Plaza. Time in each segment varies sharply between runs.

SolarPanels averaged 1.790 against 1.449. All shots there occurred within 6,000 units.
The host spent 65.0% of its time that close against 55.9% on PC. Over those shorter windows
the rates were 2.752 and 2.593. Recordings 5 and 6 include a restart. Splitting at death,
recording 6 went from 1.180 to 2.082 rounds per second. The highest host rate was 2.048.

Plaza replays followed the player from recordings 8 and 4, respectively. Using a 0.35 s
gap to separate groups, both recordings and both replays have two groups. For recording 4,
the host spent 14.57 s in range against 15.30 s and fired 21 + 11 rounds against 18 + 8.
The mean interval within groups was 0.118 s against 0.110 s. The higher rate here came
from more rounds per group and a shorter exposure. The PC script chooses a random length
in TdBotPawn.StartNewBurst. These runs do not establish equal random sequences.

The PC functions run beside ours: the way (0122F8A0) is the same bit for bit on 4000 drawn inputs, where 780 of 3000 differed by up to
0.005 unit; the flight (01230990) differs by 0.00003 or less on its acceleration, and once by one step on its turn rate; the arctangent of the emulator is a likely cause, not a proven one.

## Limits and reuse
When several links qualify the PC takes the first in octree order. This implementation tries the
nearest projection first. UE3 controller cache and anchor semantics can be reused separately from
the game's steering and door selection. The flight tests do not verify sound, spotlight, fire or
rotor dust. Host checks do not prove console rendering or timing.
