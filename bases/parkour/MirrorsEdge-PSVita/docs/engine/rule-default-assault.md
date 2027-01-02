---
title: A fresh TdActorFactoryAI spawn resolves the default template to Assault
kind: rule
scope: game
status: host-proven
commits: [08fb3cb9, 06f364f1]
files: [src/core/kismet.cpp, src/core/kismet.h, src/vita/me_sp01_vita.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
At 01bPlaza_Tunnels six officers spawned without weapons. Three came within 60 units of the idle
player with enemy, sight and line of fire set. No weapon meant zero range. Health stayed at 100.
On GOG 41238 the same inputs killed the player at frame 2245 (60 Hz).

## Cause
Only the RecycleBot path replaced AITemplate_Default. The two tunnel actions have no first recycle
link. Their officers kept the placeholder and stopped at SetupTemplateCount 0.

## Change
TdActorFactoryAI creation at 0x0124b2c2 reads the factory Template first, then the action BotTemplate
if the override is null. At 0x0124b2f7?0x0124b31f the exact Default class becomes Assault. The class
constructors reference the names at 0x01d0bc7a and 0x01d0bca2. The recycle check at 0x0125b88d
still uses the action class. Both paths use the same exact class comparison.

`td_factory_template` holds the choice for a fresh pawn. The spawn uses it, and so do the mesh warm-up
and the check of the cooked cast, so that none of them prepares the body of another template.

## Why it is safe
A null choice and other classes keep their identities. The existing LastTemplate write goes through
World::set_object. No new reference writes, damage changes, accuracy changes or level conditions.
The Flight Kismet group (eight tests), Edge factory and recycle test, office trigger and Vita office
host test passed with data.

## Proof
Use the Flight route at 48e28c75. From 01bPlaza_Tunnels run to (8420,63448,525), (11516,63448,525),
(11341,64560,380), then hold the planned death target (11341,66370,350) for 30 s. The two private
GOG traces plaza-idle/idle.csv and census.csv have identical pawn samples. The second recorder
sampled the reflected bot inventory every 15 frames. In census.log actions 4 and 5 fire at 68 and
169. At 300 all six have Assault, setup count 5 and 30 rounds in an FN SCAR-L.
`me_sp01_kismet_ai_flight_plaza_inventory` exercises both actual factories. Before the fix each
produced three unarmed Default pawns. All six now match the PC fields.

PC health fell to 75, 50, 25 and 0 at frames 1955, 2053, 2151 and 2245 after recovering from the
first burst. Host 30 Hz, unmodified death-E8 route, reached those values at 923, 973, 1023 and
1073, respawned and finished Plaza at 2011. For the seed comparison only, extend the death
deadline to 60 s and stop at first death. Seed the runtime after session start. Accept the same
four terminal hits within 2 s of PC death. One close attack takes 1.6?1.7 s and arrival and
tracking vary with the random stream and tick rate. This comparison does not imply frame parity.

| Seed | 75 HP | 50 HP | 25 HP | Death frame | Seconds |
|---|---:|---:|---:|---:|---:|
| 1 | 973 | 1023 | 1073 | 1123 | 37.43 |
| 7 | 1020 | 1070 | 1120 | 1170 | 39.00 |
| 42 | 921 | 971 | 1021 | 1071 | 35.70 |
| 100 | 929 | 979 | 1029 | 1079 | 35.97 |
| 2026 | 923 | 973 | 1023 | 1073 | 35.77 |

Before the fix all five retained 100 HP through frame 2009. Around tick_pad on the shared M5,
frames 330?899 inclusive, 2,850 samples per build, median wall time went from 0.896 to 0.984 ms,
p95 from 1.266 to 1.412 ms. Median process CPU went from 1.297 to 1.436 ms. This includes other
process threads. The seed runs alternated order. The baseline uses cfed3c5d and the fix uses
eff0e748 plus 08fb3cb9. The intervening cook changes and shared load limit timing precision.

### Campaign inventory
Link and instantiate the expanded story packages chapter by chapter with startup packages and
assets. Include Edge_SB01_Mus for Escape, FX_TextureGeneric and Stormdrain's A_VO_SP_Static.
Zero unresolved imports. Inspect placed SeqAct_ActorFactory exports whose Factory is TdActorFactoryAI.
Exclude the class default object. None of the 268 had a factory override. Counts in story order
from Tutorial, Edge, Escape through Scraper were 1, 21, 44, 19, 31, 24, 54, 21, 14, 13 and 26.
These are all eleven Default actions. Numbers are one-based exports. Ammo is the last sample
per pawn while linked on the continuous Start to Plaza run, sampled every five frames.
Every activated row produced Assault pawns with SCAR-L and 30 rounds each at first observation.

| Package | Action suffix | Action export | Factory export | Activation frame | Last ammo |
|---|---:|---:|---:|---:|---|
| Escape_R1_Spt | 0 | 10561 | 12842 | 12727 | 1 |
| Escape_R1_Spt | 1 | 10562 | 12837 | 12727 | 7 |
| Escape_R1_Spt | 3 | 10564 | 12844 | 12727 | 0 |
| Escape_St1-Plaza_Spt | 4 | 5025 | 6067 | 15651 | 23, 30, 28 |
| Escape_St1-Plaza_Spt | 5 | 5026 | 6068 | 15700 | 24, 30, 28 |
| Escape_St1-Plaza_Spt | 0 | 5024 | 6069 | 16187 | 30, 30, 30 |
| Escape_Plaza_Spt | 16 | 9120 | 10956 | unreached | ? |
| Escape_Plaza_Spt | 5 | 9123 | 10948 | unreached | ? |
| Escape_Plaza_Spt | 7 | 9124 | 10950 | unreached | ? |
| Escape_Plaza_Spt | 9 | 9126 | 10955 | unreached | ? |
| Mall_R1_Spt (SP05) | 0 | 5933 | 7182 | untested | ? |

The unchanged route lost 25 HP twice at the lift (12928 and 12978), reached Elev_R1-St1 at
13246 instead of 13465, reached Plaza at 16457 and ended at 16472 with zero deaths. The six
independent E7 action failures still give exit 1. The office death probe still survived at 49 HP.

### The invisible lift squad
The placeholder also names the body `SK_TKY_Crim_Fixer`, which no Flight pack holds: the three pawns of
actions 0, 1 and 3 collided with the player and were not drawn. One wrong class gave both faults.
`me_flight_lift_squad_is_armed_and_drawn` asks for Assault, the SWAT body, the SCAR-L and one drawn row
for each of the three.

## Limits and reuse
The early burst was closed later by [the setup of a policeman](rule-factory-bot-setup.md). The seed table
above dates from before it. GOG also lost 12 HP at frames 330 and 336. Neither early hit occurred in these
host runs. Do not infer ballistic parity from the later death. The rule only applies to this
game's AI templates. Console performance, later Plaza fights and the Mall encounter remain untested.
