---
title: A policeman's route starts where he stands
kind: rule
scope: game
status: host-proven
commits: [4ccd6c0d, 6497c6de, 78a4ed84, 79d22ea6]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_nav_octree.cpp, src/core/me_nav_octree.h, src/core/me_path.cpp, src/core/me_path_fields.h, src/core/me_sp01.cpp, src/core/me_player.cpp, src/core/me_ai.cpp, src/core/actor_collision.cpp, src/core/world.cpp, tests/unit/test_me_nav_octree.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Policemen went back to a node behind them before they left, and took other nodes than on the PC.

## Cause
1. A search started from the last node the policeman had used, even when he had left it.
2. On a link between two nodes, ours started from the nearest node. The PC starts from the link, in both directions.
3. Where several points overlap, the PC takes the first one of its octree. Ours took the order of the level.
4. A spawned policeman did not know the volume he stood in when his controller took him, so a keep-moving volume was
   ignored.
5. `IsAIBlockingPath`, `GetViewpointLocation` and `GetCurrentPose` had been written from their names.

## Change
- Each search drops the anchor he has left (0x01233200), takes the node or the link under his feet (0x00fb2340) and skips
  the nodes behind him (0x011ecf30, 0x011ef6a0, 0x011ed220). A checkpoint is never an anchor.
- `NavOctree`: entry 0x00ec40a0, visit 0x00ec3340, exit 0x00ec1f10. A box divides at its eleventh point.
- `AActor::PreBeginPlay` (0x00c10830) gives the volume after its event and before `Possess`.
- The natives above follow 0x011ea650, 0x012333a0, 0x01232f80 and 0x01233500.

## Why it is safe
- The order of the points and every distance come from the PC. Nothing was tuned.
- The octree is filled when a part of a level arrives and emptied when it leaves. It holds no object of its own.
- The volume at spawn applies to every pawn. The first tick gave the same one before.

## Proof
- Office, both squads: the eight policemen take the same nodes as on the PC in the first two lives.
- `me_flight_lift_spawned_policeman_knows_his_volume_at_once`: no volume without the change.
- `me_nav_octree_keeps_the_order_of_entry_until_ten`, `me_nav_octree_divides_at_the_eleventh`,
  `me_nav_octree_forgets_a_level`.
- `me_sp01_bot_finds_the_policeman_in_his_way`.
- Policemen who go round in circles, per 100 s of life: 0.07 at the lift (0.30 to 0.39 before, PC
  0.00) and 0.16 in the Plaza (0.33 before, PC 0.08).

## Limits and reuse
- The natives of cover (nine, `TdCover`) do not exist in the port: no policeman takes cover.
- The octree is the one of the engine (`FNavigationOctree`), the rest belongs to this game.
