---
title: Loose bodies push each other, and a mover pushes them
kind: rule
scope: engine
status: host-proven
commits: [865383de, 96dcfa1b, aaeb2776, 8f65c528, e212b4c0, f52b6f26, 7a9966d5]
files: [src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/me_body_pairs.cpp, src/core/me_body_pairs.h, src/core/collision.cpp, src/core/movement.cpp, src/core/movement.h, tests/unit/test_me_loose_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
A loose thing met the level alone. Two boxes went through each other, a door that opened went through a box, and the pile of the storm drain in
chapter 2 could not be woken: its parts overlap, and without contacts between them it would have fallen through itself.

## Cause
Each body took its step by itself, with rays from its middle to its own corners. A ray that starts inside another shape finds no way out.

## Change
1. **A group.** All bodies that can reach each other in a tick take their step together. The contacts of two shapes come from
   `me_shape_contacts` (`me_body_pairs`), boxes and balls. One that is asleep wakes when another touches it, and those that touch fall asleep together.
2. **Overlaps.** What is deeper than the two skins is pushed apart with a speed of half the depth in one step, and the bodies keep that speed.
   The number is FITTED on the first tick of the pile recorded on the PC, it was not read in the library.
3. **Movers** (0x00d46230: the PC moves the body of a mover to the pose of its component). An `InterpActor` with `BlockRigidBody` is a body without
   weight limit that only its track moves. Near a body that is awake it is met shape against shape, with the speed that its track gave it. What sleeps in
   its way wakes. This needs shapes that fill the box around them, or nearly, as a round pole does. For any other shape the rays stay.
4. **Who meets whom** (0x00f8c6b0, 0x00ac525d): one of the two has to take the channel of the other. See
   [the volumes](rule-a-loose-body-stops-at-a-volume.md).
5. **Rails.** A thin bar under a long board lies between the points that the rays ask. Two lines along the lower face find it.
6. **PrePivot.** The mesh of an actor can stand away from its place. The body takes that way too. The swing poles have it: without it the pole of the
   storm drain was 490 units off.
7. **A fast thing.** One that goes farther in a step than its points look asks one ray more, along its way. Its middle stops at the surface.
8. **Fewer rays.** A look at the walls reaches as far as the body goes in the tick, and is kept until it has gone about that far, for 15 steps at most.
   The rays of one look share a batch. The props and movers of the level are listed every 60 ticks, and one mover in a tick has its shapes read. Until
   then the rays meet it. `ME_LOOSE_RAYS_SLOW=1` asks everything every time.

Switch: with `loose_new` off, the default, nothing of this runs.

## Why it is safe
- A body that nobody touches takes the step it took before, through the same code.
- A mover without a body near it costs one distance in each tick with a body awake, and nothing when all sleep.

## Proof
MEASURED on the host against the PC without PhysX hardware (`ME_PILE_PC`, `me_body_pairs_the_pile_jumps_as_on_the_pc`). Six blocks, a board and a pole
are woken by the action of the level, as in the game:

| Part | Height after the first tick, here / PC | Highest, here / PC | It started at |
|---|---|---|---|
| Block 4 | 3589.2 / 3588.6 | 3602 / 3628 | 3584 |
| Block 5 | 3602.3 / 3603.4 | 3622 / 3690 | 3596 |
| Block 7 | 3590.0 / 3591.2 | 3606 / 3621 | 3584 |
| Blocks 2, 3, 6 | 3583.3, 3585.0, 3583.5 / 3583.3, 3583.2, 3583.3 | 3585 / 3583 | 3584 |
| Board | 3574.1 / 3577.6 | 3575 / 3581 | 3580 |
| Pole | 3577.0 / 3577.3 | 3577 / 3577 | 3577 |

The same three jump, the same five do not, and all sleep after 26 ticks.

`me_loose_prop_a_mover_pushes_it`: a swing pole goes 90 units towards a sleeping block and pushes it 79 of them, at the speed of the pole. When it goes
away, or when nobody says that it moved, the block sleeps on. `me_body_pairs_find_where_two_shapes_touch` holds the contacts of boxes and balls.

Nine programs with one fault each turned a case red: no contacts between bodies, no mover, a mover without its speed, no waking by a mover, no PrePivot,
no rails, no push out of an overlap, no ray for a fast body, and channels that both sides have to take. With every ray asked each time the same cases pass.

With the switch on: the loose props, the grenades, the dropped weapons, the rat, the barged door and the dead policemen, 45 cases, one of them skipped for
want of characters of chapter 2. NOT DONE: a whole chapter with these bodies, and the console.

## Gain
A box, a door and a pile behave as things. MEASURED on the host, which other work kept busy:

| Place | Awake | Rays a tick | Time a tick | Longest tick |
|---|---|---|---|---|
| Door of the office after a barge, cooked level | 1 | 23, before the two savings 53 | .12 to .13 ms | .4 to .7 ms, before .8 to .9 |
| Pile of the storm drain, level not cooked | 7 of 8 | 127, before 169 | .56 to .68 ms | 2.7 to 4.0 ms |

A tick on the console takes many times longer than on the host, so more than 1 ms is likely in both places while things move. That lasts under a
second for the pile. **The switch stays off until the console has measured it.** The line `loose bodies:` of the log gives the figures.

## Limits and reuse
- **The pile is not the PC's after the first tick.** The blocks jump, but lower: the PC goes on throwing them for ten ticks. The end of each run on the PC
  hangs on the smallest difference too. The board stays 7 units lower here, pressed down by the pole.
- A convex shape is read as the box around it. A loose thing that is no box is too big at its corners. How many there are was not counted.
- She does not push a loose thing by walking into it. Neither does the PC.
- The mover is met at the place where it is at the end of the tick, with its speed over the whole tick.
- Of the two materials of a contact the mean is taken. This is the documentation of the library, not read in the program.
