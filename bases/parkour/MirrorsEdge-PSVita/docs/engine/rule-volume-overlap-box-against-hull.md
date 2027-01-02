---
title: A volume is tested against the box of the pawn, along every axis
kind: rule
scope: engine
status: host-proven
commits: [bb278204, e8eb41b8]
files: [src/core/actor_collision.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_pain.cpp]
games: [Mirror's Edge]
---
## Problem
On the last roofs of Jacknife the player stumbled and lost health on barbed wire 460 units away from her.

## Cause
Two faults in `brush_hull_overlap`.

1. **A miss was a hit.** The sweep of a move leaves time 1 when it misses. `component_contact` then pulls the time back a
   little, and `move_crosses_volume` took it for a contact. Every move inside the enclosing box of a volume touched it.
2. **Face planes only.** We pushed each face of the hull out by a cylinder. On the PC `AActor::IsOverlapping`
   (0x00b93a80) takes the box around the component of the pawn, and `FKConvexElem::PointCheck` (0x00dd3390) separates
   it along the axes of the box, the faces of the hull, and each edge of the hull crossed with the box axes. An axis
   whose square is under 0.0001 is skipped. The box branch of `LineCheck` (0x00dd23b5) uses the same axes for a move.

## Change
- A sweep that ends at time 1 is not a contact.
- `hull_box_overlap` tests the missing axes in the frame of the hull, with `VertexData`, `EdgeDirections` and
  `FaceNormalDirections` of the package. The body is a box in Mirror's Edge.
- The normal is the side with the least depth, chosen as 0x00dd2f50 does: both sides of an axis are compared with the
  depth found before this axis.

## Why it is safe
The face planes still answer first, so the new axes run only for a body that passes them. Alice keeps the old test.

## Proof
- `me_campaign_move_beside_a_volume_does_not_touch_it` drops her at the place of the fault. Without the change she
  stumbles on the first ticks and dies.
- `me_campaign_volume_overlap_is_box_against_hull` compares every volume near a checkpoint with an independent
  projection onto the two bodies: 75,464 places, none wrong. The old test failed 814 of 100,859 in its first form.
- `test_me_pain_edge`: the push of the wire is now horizontal, the nearest side of her box. This number comes from the
  PC function, not from a PC recording.

## Limits and reuse
- Core edits change the identity of cooked collision: recook before a run.
- For another UE3 game: a trigger or a hurt volume that answers far outside its shape is this rule.
