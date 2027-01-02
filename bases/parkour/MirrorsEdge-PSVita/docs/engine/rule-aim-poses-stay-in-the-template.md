---
title: The aim poses of an animation tree stay in its template
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [0febec04, 69a2dcd0]
files: [src/core/world.cpp, src/core/world.h, src/core/template_copy.cpp, src/core/template_copy.h, src/core/vm.cpp, src/core/vm.h, src/core/props.cpp, src/core/props.h, src/core/animtree.cpp, src/core/animtree.h, src/vita/me_main.cpp, tools/reference_stores.txt, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Each policeman has his own copy of the animation tree `AT_Cop`. Nine of its 90 nodes hold tables of aim poses, one
rotation and one offset for each bone and each of nine directions. The copy took all of them. Twelve men in the Avenue
held 6.8 MB on the host, equal byte for byte. The first question of a script to a new man pays for the copy in one tick.

## Cause
The PC does not do this. `UAnimNodeAimOffset::PostAnimNodeInstance` (`0x00cfe210`, slot 73 of the vtable) stores the
source node in `TemplateNode` and empties `Profiles` in the copy. Seven classes use it, among them `TdAnimNodeAimOffset`,
`TdAnimNodeDirBone` and `TdAnimNodeLean`. `SetActiveProfileByName` (`0x00cef790`) and `SetActiveProfileByIndex`
(`0x00cf6330`) read the profiles of `TemplateNode`. Our readers did so already. Our copies never set it.

## Change
- A copy of a node of `Engine.AnimNodeAimOffset` or of a class below it leaves `Profiles` empty, without a copy that is
  thrown away afterwards, and stores its source in `TemplateNode`. The copy of a copy names the first source.
- A tree that lies in the package of a level, for example `AT_Helicopter`, is copied whole as before. Its copy names no
  template. On the PC the pointer keeps the template alive. In ours a level takes its objects along.
- What a man writes stays his own: the profile in use, the aim and the weights are fields of his node.
- The walk that collects the nodes of a tree skips `TemplateNode`. It leads out of the tree.
- Nothing is made at the first man. The one table is the one that came with the package of the tree.
- `aim_copies.flag` or `ME_AIM_COPIES=1` gives each copy its tables again.

## Why it is safe
- A copy reads a template only when the template comes from a package that stays (`World::aim_source`): not from a level
  (`kMayLeave`) and not made by a script (`kMayDie`). So `TemplateNode` cannot name an object that is gone.
- `TemplateNode` is stored with a report, so a departure sees it.
- Alice keeps the copies. Its executable was not read for this.

## Proof
- `me_flight_policemen_read_the_aim_poses_of_their_template`: three men of the Plaza, 27 nodes, no table in any of them,
  no node of the template in their trees. Then the same tree copied with and without the switch, by the walk and by the
  list. The case was red twice on the way: once because no class was recognised, once because the walk followed
  `TemplateNode` and took the nodes of the template into the tree of each man.
- `me_flight_tree_of_a_level_keeps_its_own_aim_poses`: every tree that is loaded at the lift, copied, and copied again from
  the copy. The nodes of `AT_Helicopter` hold the poses of their template both times and name nothing, 44 other nodes read
  a template that stays. Red before the tree of a level was left out.
- Flight seeds 1 to 3, whole route, and the Office with two deaths, against the switch, at console speed: the same place
  of each actor in every tick, the same poses on the screen (hash of the skinned meshes), the same order of levels,
  scripts, scenes and triggers. Every 60 ticks a hash of every property of every object is the same. For this hash a node
  counts the tables that it reads. Equal states include equal random draws.
- `ME_CHECK_AIM_POSES=1` keeps a copy of each template and compares it at every tick: whole Flight to the Plaza,
  22 templates, 320,834 comparisons, 0 writes.
- `ME_CHECK_TEMPLATE_LIST=1` on the same route: 1,318 copies, 93,101 references, 0 differences.

## Gain
### Host
Measured: largest heap of the parts of Flight seed 1, this change alone: Avenue 299.8 to 290.6 MB, `Office_AfterCS` 269.1
to 261.3 MB, tunnels to the Plaza 289.5 to 285.8 MB, Plaza 225.3 to 217.5 MB. The numbers count the rounding of the allocator. The tables are names and 32-bit floats, so the console saves nearly the same bytes (computed).

Building a man, measured on 58 men of Flight seed 1: 0.38 million instructions less for each, 1.3 for the first.

### Vita
Not measured yet. Compare the free memory in the Avenue and the arrival of a man with and without `aim_copies.flag`.

## Limits and reuse
- A tool that shows the poses of a man must read them through `TemplateNode`.
- Any other table of a template that nobody writes can stay there in the same way, when the PC does so.
