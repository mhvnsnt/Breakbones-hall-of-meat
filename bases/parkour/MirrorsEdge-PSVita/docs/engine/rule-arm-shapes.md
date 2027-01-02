---
title: Give a forearm its other shape when the hand turns
kind: rule
scope: engine
status: host-proven
commits: [d8cbf4aa, b41580ab, b1b8fb91]
files: [src/core/morph.h, src/core/morph.cpp, src/core/me_player.cpp, src/core/animtree.cpp, src/core/anim.cpp, src/vita/mesh_shapes.h, src/vita/mesh_shapes.cpp, src/vita/me_sp01_vita.cpp, tests/unit/test_mesh_shapes.cpp, tools/pc_function_bench/cases_player.py, tools/pc_function_bench/host_player.cpp]
games: [Mirror's Edge]
---
## Problem
When Faith turns a hand, the skin of the forearm narrows at the wrist.

## Cause
One roll bone turns the skin of a forearm. Four morph targets of the package put the lost volume back, and nothing here
read them. `Update1pArms` was an empty native.

Read in the executable:

- `Update1pArms` (0x012b48c0) runs in the tick of the player, on the bones of the last pose. It takes the Z axis of the
  roll bone in the frame of the forearm bone. The arc sine of its Y, times 2/π, is the turn: 1 for a quarter. One node of
  the arm gets the positive part, the other one the negative part.
- It does nothing when the first material of the mesh is not a constant instance.
- `UAnimTree::GetActiveMorphs` (0x00cef0b0) collects the shapes. A weight node under .01 gives nothing (0x00d0e620).
- A component looks for a target in its last set first (0x00d1a040).
- `SetNodeWeight` (0x00d0d430) writes the number as it is: no limit, no rest.

A target is a list of vertices of level 0 with a move and a change of the normal, 18 bytes each. The four have 257, 230,
253 and 233 of the 4,037 vertices. None of the four sets a property: their list of properties is empty. The reader of
exports refused such a list, so the first version of this change drew nothing new, without an error in a test. It now says
where the empty list ends, and the checks of the target decide.

## Change
`core/morph.h` reads a target from the package and the weights from the tree of any component. `MeshShapes` adds the
active ones to the bind pose, before the bones move it, on the thread that skins. The same weights as in the last picture
cost a comparison. No cook and no new file: the start keeps the 17.6 KB of the four exports with the meshes of the player.

`arm_shapes_off.flag` on the console and `ME_ARM_SHAPES_OFF` on the host keep the one shape of before.

## Why it is safe
Only the weights of the four nodes are written, and only the drawing reads them. A mesh with another number of vertices
than the target names is refused.

## Proof
- Machine code: case `forearms` runs 0x012b48c0 with 0x00d0d430 on 4,000 pairs of bones. The four weights are the same to
  0.0003.
- `mesh_shapes_move_their_vertices_and_give_them_back`: two shapes with a common vertex, both layouts of the skin data. A
  shape that goes off leaves the bytes of the bind pose.
- `mesh_shapes_follow_the_turn_of_a_forearm`: known turns, the arm in any direction.
- `mesh_shapes_of_the_player_fit_her_cooked_arms`: the four targets of the package on the cooked mesh. Each moved vertex
  hangs on a bone of that arm. The weights of her own tree put on one shape each, and a weight of .0099 none.
- Seven wrong programs are red: the other side, no angle, a refused empty list, a weak node that counts, the normal left out,
  a shape that never goes off, the last shape wins.
- Flight from its start to the end of the office, 8,547 ticks, with and without `ME_ARM_SHAPES_OFF`: the state of the game is
  the same, the skin differs in 8,422.

## Limits and reuse
- The cost of the four shapes on the console is not measured.
- The place in the executable that adds a shape to the vertices was not found. That the change of the normal is added and
  the sum made one long again comes from the format, where 128 means no change.
- No recording of the PC has the four weights yet.
- The lighter levels of a mesh have no shapes. The player has one level.
