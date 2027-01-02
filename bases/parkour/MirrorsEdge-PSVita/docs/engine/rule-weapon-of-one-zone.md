---
title: Bind and load a weapon that only one zone exports
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [b1108e05, d1e38c39, e30aadb63, 43fb3d25c, 230fc18bc]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/me_sp01.cpp, src/core/me_sp01.h, src/core/me_level_factories.h, src/vita/me_characters.h, src/vita/me_characters.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, tools/me_cook_characters.cpp, tools/perf_check.py, tools/deploy/recipes/complete.py, tools/deploy/install.py, tests/tool/test_release_complete.py, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The officers of Flight E7 held an invisible shotgun, and nothing said so.

## Cause
Three separate faults hid the Remington 870:
- The cook wrote only the pistol and the rifle.
- The weapon class is in a startup package, but its mesh is an export of `Escape_St1_Spt`, a level of E7. At boot the
  linker makes an empty object for that import. The level arrives later with the real mesh, and the class default
  keeps the empty one. The spawned weapon had no skeleton, so no socket transform either.
- The renderer listed the weapon meshes once, at the first load of the cast.

## Change
- `animtree_loaded_mesh` returns the export that now stands for an empty import. The pose of a component puts it in
  that **instance** on its first use. The class default keeps the empty object: the unload of the level clears the
  instances, and the next visit works again.
- `retain_story_animations` keeps the native bytes of the weapon mesh of each AI factory that arrives. Without this,
  the package frees them before the renderer reads them.
- `load_weapons` runs at each zone change, between two renderers. It keeps the weapons of `kArmedTemplates`, adds
  those that the factories **of the zone to draw** equip, and frees the others. A weapon in the player's hands stays.
- A renderer that streams the levels lives through the whole chapter and gets the meshes once. `keep_weapons` then
  reads every base `weapon-*.vsk` of the pack at the first load, and no row moves later. The same mesh can arrive
  from another level, with another export number. The cook records each file and its full UE3 path in
  `characters/weapon-paths.list`. Loading joins these names to the files present on disk. A frame compares the
  path against the outer chain, including numbered names, without building a string or opening a file.
- Among providers of the same mesh the current level and export win. Otherwise the lowest package name then
  lowest export number win, independently of row order. Packs predating the index still match their original
  package and export. Recook the characters to enable cross-level lookup. Release checks require the index.
- A visible weapon with no cooked mesh gives one `SP01 cast not drawn: ...: no cooked weapon` line.
- `me_cook_characters` writes the mesh of **every weapon that a pawn of the zone can hold**, and names none:
  `given_weapons` (src/core/me_sp01.cpp) reads `MainWeaponClass` and `OtherWeaponClasses` of the templates, the
  `InventoryList` of the factories, the pickups and `SeqAct_GiveInventory`.
- The cook writes `weapons.list`: for each weapon file, the largest number of pawns that hold it in one zone.
  `size_weapon_rows` makes the rows from it. The row of the player takes the largest weapon. A weapon that is larger
  than the common ones, and whose lighter level fits in a common row, gets one large row (`kLargeWeaponRows`): the
  first holder shows the full mesh, the others the lighter one.
- `me_cook_characters --check-weapons` is red when a weapon that a pawn of a zone can hold is not in the pack, or has no
  row that takes it. `cook.sh` runs it for each zone, and `complete.py` for the release. `KNOWN` of
  `tools/perf_check.py` is empty: a missing weapon is always red.
- The tree of a body takes the same way as its mesh. `AT_Cop.AT_Helicopter` of the gunner is an export of a level, and
  the import of his startup class stays an empty object: his tree had one node, and he stood in the bind pose with
  both arms out. `init_graph` puts the loaded copy (`Linker::loaded_copy`) in the component on its first use.
- Asset names are compared without case. The sniper template says `SK_TKY_Cop_Swat_Sniper`, the package
  `SK_TKY_Cop_SWAT_Sniper`: with an exact comparison the body was missing.
- The lens of the M95 has no picture. Its colour comes from its graph, like every material without a picture: see
  [the bodies of the enemies](rule-enemy-bodies-from-templates.md).

## Why it is safe
An import that was resolved at boot takes the same path as before. A level kept in memory from the zone before is not
in the level list of the zone to draw, so it adds nothing. The weapon rows are sized on the rifle, which is larger.

## Proof
The chapter 7 cook contains both `weapon-Boat_Deck_Spt-7024.vsk` and `weapon-Boat_Chase_Spt-3316.vsk`
for the Beretta. Both have 3,074 vertices in the first mesh and 973 in the next. Their textures differ.
The cook reported no missing weapon in E0 through E6. For the actual E5 export 3316, `me_find_weapon`
returned the Chase file with both providers and the Deck file with Chase removed from the in-memory list.
`me_weapon_mesh_paths_survive_level_changes` also exercises an absent local provider, multiple providers,
different groups and instance numbers. The Flight test checks exact providers and packs without the index.

PC recording of 2026-12-22, GOG 41238: in 51 drawn poses, `LocalToWorld` of the shotgun over that of bone 55
(`RightWeapon`) of the officer is the identity within 0.003 units. The port gives the identity within 1e-6. With the PC
matrices the cooked mesh and the package mesh differ by less than 0.00001 units.

On PC the player can take it from behind (move 18, 58 ticks) and drop it with its five shells. With the same steps the
port takes it at the same tick.

- `me_flight_shotgun_is_in_the_hands_of_the_officer` checks the grip and the bones against the PC values.
- `me_flight_player_takes_and_drops_the_shotgun` checks the hands of the player, then the pickup.
- `me_flight_shotgun_is_in_memory_only_in_its_zone` goes E6, E7, E8, E7, E4 and counts the weapons.
- `me_flight_player_carries_the_shotgun_from_the_avenue_to_plaza` takes it in E7 and walks into volume 2216. The level of
  the mesh leaves, and the shotgun is held and drawn at every tick, with its five shells and its texture. The test is
  red when `load_weapons` forgets the weapon in her hands.
- `me_flight_weapons_keep_their_rows_for_one_renderer` reads the weapons in E6, goes to E7, E8, E7 and E4, and finds the
  same rows each time. In E7 the officer holds the shotgun that was read before its level. Without `keep_weapons` four
  of its checks fail.
- `flight.route` with streamed levels (1,024 units a slice, be098cbb): the shotgun is drawn on its 509 frames, and no
  visible character is missing.
- `me_flight_every_weapon_of_a_pawn_is_in_the_pack`: red on the pack of g18, green on the new one.
- `me_flight_gunner_holds_the_machine_gun`: red on the pack of g18 (the line of the missing weapon), green on the new one.
- `me_flight_gunner_shoots_from_the_place_of_the_pc`, against 103 rounds of a PC recording of the same helicopter
  (25 Dec 2026): 15 rounds, each with its muzzle flash. His tree has 17 nodes. In the pose of his birth the round
  starts 0.06 units from the place of the PC (43.3 ahead, 5.5 right, 2.3 below him). It was 55 units away in the bind
  pose.

- Chapter 2, 2026-12-25: 4 enemy bodies and 5 weapons come out of its 11 zones. The M95 has 5,889 vertices and the MP5K
  4,640, less than the rifle (6,425), so the weapon rows do not grow. The Edge and Flight files made by this tool and by
  the one before are the same bytes. Nobody has seen the sniper on the console yet.

## Limits and reuse
With streaming, the shotgun is in memory in every zone: 148 KB of vertices with its lighter mesh, 23 KB of indices and
175 KB of texture. These are sizes of the data, not a measure on the console.

1. **The FN Minimi of the helicopter gunner** costs, in the Flight (sizes of the data, not a measure on the console):
   546 KB of meshes with the lighter level, 307 KB of texture, and 415 KB of rows (two rows of 10,748 vertices in the
   place of 6,425, two streams of 24 B). One size for all the rows would cost 1.87 MB.
   **A body that nobody sees**: the PC computes the bones of a body when it is attached, and then only while it was
   drawn less than one second ago (USkeletalMeshComponent::Tick, 0x00d24b60) or with `bUpdateSkelWhenNotRendered`. A
   gunner whom she never saw shoots from the pose of his birth. Ours goes on to aim, so his rounds start up to 31
   units from there. Not changed here: the rule holds for each guard, and it needs a test with guards who come into view.
2. **Dropped weapons.** Done: `rule-dropped-weapon-is-drawn.md`.
3. **Effects of the shotgun.** The muzzle flash, the ejected shell and the tracer of the class defaults of the shotgun
   are empty imports too, like those of the FN SCAR-L. They are not bound.
