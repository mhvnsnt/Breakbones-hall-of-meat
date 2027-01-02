---
title: Take the inverse root from one processor and keep wide sums in a double
kind: platform
scope: engine
status: host-proven
commits: [50a12920, 7c740a27, 925715da]
files: [src/core/detmath.h, src/core/detmath.cpp, src/core/inverse_sqrt_table.h, tools/inverse_sqrt_table.py, tools/inverse_sqrt_table.c, src/core/me_parkour.cpp, src/core/skelmesh.cpp, src/core/movement.cpp, src/core/me_path.cpp, src/core/bsp_check.cpp, src/core/component_time.cpp, src/core/hull_check.cpp, src/core/cylinder_check.cpp, src/core/pc_placement.cpp, src/core/actor_collision.cpp, tests/unit/test_detmath.cpp, tests/unit/test_hull_check.cpp, tests/unit/test_cylinder_check.cpp, tools/pc_function_bench/pcfn.py, tools/pc_function_bench/sweep/pc_sweep.py]
games: [Mirror's Edge]
---
## Problem
The same play of chapters 5 and 7 ended on another tick on the PC than on the Mac: 25,217 and 25,331, 17,894 and 18,012.
A fault seen on the Vita could then be absent from the PC.

## Cause
Two things in `src/core` depended on the processor.

- The PC game makes a unit vector with `rsqrtss` and one Newton step. Our PC build used the instruction, the Mac and the
  Vita started from an exact root. The result differs by 1 or 2 last places. The game then rounds the acceleration of a
  walk to tenths, so on the edge of a tenth a last place becomes 0.1 (chapter 7, tick 7826: -598.5 and -598.4).
- `long double` has 64 bits in our PC build and 53 on the Mac and the Vita. The game sets the x87 to 53 bits
  (`_controlfp`, read by the recorder), so the PC build was the wrong one.

## Change
`detmath::inverse_sqrt_estimate` answers from a table of 8,192 steps, measured with `tools/inverse_sqrt_table.c` on the
AMD Ryzen 7 5800X that made the PC recordings. All builds take it, the PC too. `detmath::refined_inverse_sqrt` adds the
Newton step and replaces the two copies in `me_parkour.cpp` and `skelmesh.cpp`. Each `long double` is a `double`.

The table is a header and not an `.inc`: the key of the cooked files is made of the `.cpp` and `.h` files only.

The checks of a hull, a cylinder, a placed mesh and the BSP had an exact root on all builds. That kept the builds equal, but
not equal to the game. They take the table as well. A box that stands in the hull of a brush is now tested by
`box_hull_point`, the function that the meshes had already.

## Why it is safe
On the Mac the change to `double` leaves the machine code of the six files as it was, but for the order of one `fabs`
and one rounding. The table gives the measured answer for each of its rows in 121 exponents.

## Proof
- Chapter 7 on the Mac: all 17,895 ticks are those of the PC, bit for bit. Before, 57 of the first 7,826 differed.
- Chapter 5 on the Mac: the same up to tick 6,647. There she turns to a guard who stands elsewhere on the PC. The code
  of the guards' ways used `long double`. That this is the reason is not proven: it needs a play of this change on the PC.
- The bench of PC functions on the Mac, against the table of g28 (g29 has none of its own): 11 functions differ, 28
  before. 613 are the same, 590 before. The moves, the ways of the guards and the grabs now give the PC bits.
- `inverse_sqrt_estimate_is_the_one_of_the_recordings` compares the table with the instruction when it runs on that
  processor. `core_sources_compute_the_same_on_each_processor` finds 9 places in the code before this change.

- The checks beside the PC functions in an emulator that takes the same table (`tools/pc_function_bench/sweep`), rows with
  other bits:

| Rows | Before | Now |
| --- | --- | --- |
| 4,248 sweeps against a cylinder | 584 | 0 |
| 1,752 places in a cylinder | 210 | 0 |
| 1,824 moves against one mesh by its hulls, 4 levels | 295 | 0 |
| 1,824 places in one mesh by its hulls, 4 levels | 90 | 0 |
| 700 moves against one mesh by its triangles | 162 | 20 |
| 500 moves, 500 places at the BSP of Escape_Off | 0 | 0 |

- A last bit can turn a contact. In `hull_check_a_box_meets_one_triangle_like_the_pc` two axes meet the box at the same
  time. With an exact root the edge wins and the normal is (0, .37, 0). With the root of the recordings the face wins and it
  is (0, 1, 0). The old answers of the two unit cases came from an emulator with an exact `rsqrtss`.

## Gain
Equal plays, not speed. The cost on the Vita is not measured. The table takes 16 KB.

## Limits and reuse
- Another processor has other estimates. With the table that Rosetta gives on a Mac, she dies once in chapter 5. So the
  original game too can end a fight in another way on another PC. This table is the one of the recordings.
- Of the 700 moves against triangles 19 still have another last bit and one another normal. Lines (a box without a size)
  have some more. Both were there before.
- Other places take an exact root without the Newton step: `natives_core.cpp`, `particle_life.cpp`, `foot_placement.cpp`,
  `projectile.cpp` and some others. They are the same on all builds. What the PC does there is not read again.
- `std::cos`, `std::acos` and `std::atan2` on a double still come from the library of each system in `me_parkour.cpp` and
  `movement.cpp`. A difference there would need a last bit of a double to change the rounded float.
