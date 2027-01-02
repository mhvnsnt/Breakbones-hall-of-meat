---
title: Name the winner of a tie and leave no float function to the system
kind: platform
scope: engine
status: host-proven
commits: [b21fee3b, 5609af20]
files: [src/core/collision.cpp, src/core/collision_instanced.cpp, src/core/actor_collision.cpp, src/core/character_light.cpp, src/core/morph.cpp, src/core/foot_placement.cpp, src/core/pose_plan.cpp, src/core/animtree.cpp, src/core/me_ragdoll.cpp, src/core/me_rigid_body.cpp, src/core/crowd.cpp, src/core/me_ai.cpp, tests/unit/test_collision.cpp, tests/unit/test_detmath.cpp]
games: [Mirror's Edge]
---
## Problem
With [one root for all processors](platform-root-of-one-processor.md) the plays of chapters 5 and 7 were still not equal on
the PC and the Mac. Chapter 5 parted at tick 6,647 of the trace and ended 22 ticks apart. In chapter 7 three rows of 17,866
had another height.

## Cause
Both are answers that the C++ library may choose.

- `std::nth_element` leaves the elements in an order of its own. The collision tree gave it a comparison that calls two faces
  with the same middle equal. Two faces in one place, front to back, then came in another order from libstdc++ (PC cook, so
  also the card) than from libc++ (Mac). This order is the rank in the cooked file and decides between equal times. MEASURED: 123 of 168
  collision files of chapter 5 differ between a cook on the PC and one on the Mac. In tick 1477 a shot meets such a pair of
  Mall_HW_Art. One machine takes the front, the other the back. The side with a decal then draws one more random number.
- `std::asin` of a float has another last bit in each library. It turned the forearm in `morph.cpp`. On the Mac 7,887 of
  2,493,911 inputs are not the rounded value.

## Change
- The comparison of the tree ends with the number of the triangle, and each leaf is sorted. The order is that of the package
  inside a leaf, and it is the same from each compiler.
- The packed tree sorts a leaf before it makes the box. `min` of -0 and 0 keeps the first one, so 111 of 197 files still had
  other zeros in their boxes with the first version of this change. No contact depends on that sign.
- `actor_trace_hits` and the list of the actors of a level keep the order of the list between equals. The lamps of a figure
  use their place.
- Seven files of the game state take `detmath` for sines, tangents and powers of a float. The distance of the guards in
  `me_ai.cpp` is a root of doubles and not `std::hypot`. 01247d50 keeps the differences and the squares on the x87. COMPUTED:
  with floats 1,091 of 400,000 places within .002 of the limit of 400 fall on the other side.

## Why it is safe
Between equal times there was a winner before too, the one that the library left. Only its name is fixed now.
`detmath` gives the rounded double. The PC game computes these on the x87, which is a double here.

## Proof
- `collision_first_of_two_faces_in_one_place_wins_in_any_tree`: 180 wrong with the old comparison, 0 now.
- `core_game_state_takes_no_float_function_of_the_system` reads the sources: 18 places before, 0 now.
- `asin_of_a_float_is_the_rounded_one`: 0 wrong. The library of the Mac fails in 313 of the same values.
- MEASURED: with its new collision files the Mac plays chapters 5 and 7 as the PC did with its own files of g30. All rows of the
  trace (25,353 and 17,865 ticks), all rows of the guards (99,465 and 53,762) and the hash of each tick are equal, bit for bit.
  Before, chapter 5 ended at tick 25,331. The hash of the whole world, one tick in 250, still differs: that PC program has the
  old `asin`. Two programs of this change are NOT compared yet.

## Gain
Equal plays, not speed. The cost on the Vita is not measured.

## Limits and reuse
- OPEN: which of two faces in one place the PC game takes. It keeps the first of its walk through the tree of the mesh, nearer
  child first, and of several things the one that its octree gave last. MEASURED beside the PC functions with 15,000 lines and
  moves in four levels: the order of our tree parts from it in 701 contacts, the order of the package in 740, the order of the
  package inside each mesh in 710. No simple order is the one of the game, so ours stays between things. Inside one mesh a
  moving box is settled: [it walks the tree of the PC](rule-box-meets-a-triangle.md).
- Every collision file has to be cooked again.
- The sorts of `src/vita` still leave equals to the library. They are part of the picture and were not looked at one by one.
- A double from the library is left where the result is rounded to a float.
