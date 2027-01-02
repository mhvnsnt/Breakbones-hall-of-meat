---
title: Keep what a level can show later, not only what its guards carry
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [18fc0e0c]
files: [src/core/me_sp01.cpp, src/core/me_sp01.h, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The game stopped with "native export was not retained before package release":

| Where | When | Asset |
| --- | --- | --- |
| Chapter 4, the fight with the boss | the second start, after she missed the disarm and died | the body of the boss |
| Chapter 5, `Mall_Ambush` | the first start, second 11 | the shield of a riot policeman |
| Chapter 9, `End_game` | the first start, second 13 | a policewoman of the last scene |

## Cause
The PC keeps its packages open. Ours closes them, and `retain_story_animations` first keeps the clips and meshes that the level can
ask for. It knew the guards, their weapons, the helicopters and the groups of a scene. It did not know a figure that is placed in
the level, nor a thing whose class stands only as a text in the template of a guard. A first start could hide it: the figure
was read while the package was still open.

An old branch had the repair for the boss (7cbc20c1) and the one for a used prop (8e699e98). They never reached a build.

## Change
`retain_story_animations` follows these references too, without a name of a map or an actor:

- every `SkeletalMeshComponent` of an actor that is placed in a level: its mesh and its clips, also when it is hidden. A valve that
  she turns is one of them.
- the mesh of `SeqAct_SetSkeletalMesh`.
- every class that a text of an `AITemplate` names, when it is no weapon and no guard: the meshes `Mesh1p` and `Mesh3p` of its
  default object. The shield is one.
- the weapon of a factory with an `InventoryClass`, which lays it on the ground: both views, because she can take it up.

Play wants only the skeleton of a placed figure. So it is read at once, and the triangles are not kept.

## Why it is safe
Nothing that was kept before is dropped. The work has the same steps, with a look at the clock after each figure.

## Proof
The first fight with Celeste loads two exports of the same pistol mesh. The weapon class first resolves
to Boat_Deck_Spt 7024. That package leaves on the way to the chase. The other copy in Boat_Deck-Chase_Spt
3071 was already closed, so loading Boat_Chase failed. Match the first and third person meshes named by
a guard's weapon classes by object path on arrival, as for the guard's own mesh. This keeps the native
bytes of each provider until that provider leaves.

`me_boat_weapon_survives_the_departure_of_the_deck` checks both meshes at Boat_Sniper_Interior once both
packages have closed. The second mesh alone failed before the change. The additional bytes depend on the
weapon meshes in the overlapping levels and have not been measured on the console.

MEASURED on the host, 25 Dec 2026, with the session of the console and the pad alone. All four cases are red on g18 (ed738631).

- `me_campaign_disarm_retry_from_save`: she misses the disarm, dies, starts again, presses the button in the window and wins. The next
  checkpoint comes and the stick moves her. On g18 the second start stops the game.
- `me_campaign_disarm_first_try`: the same with the press at the first try. On g18 she could walk on, with the missing asset reported.
- `me_campaign_shield_of_a_riot_policeman_is_kept` and `me_campaign_hidden_figure_of_the_last_scene_is_kept`: 20 s of `Mall_Ambush` and
  `End_game`. On g18 both stop.

What it costs, 2 s after the start, in 26 zones of chapters 2 to 9 (kept bytes and decoded data together, about 19 to 26 MB):
0 to 208 KB more, mostly the shield with 69 KB. One zone, `SP03_Rooftop_01`, needs 410 KB less, because a body is now read at once.

## Limits and reuse
- Host only. The time of the extra reads on the Vita is not measured.
- The rule follows references. An asset that a script finds by a name that it puts together is still not kept, and still stops the game.
- `TdActorFactoryPickup` has no code of its own in this tree, so no case shows a weapon on the ground here.
