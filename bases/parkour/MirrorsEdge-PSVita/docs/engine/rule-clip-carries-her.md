---
title: A clip with root motion carries her, whatever the move
kind: rule
scope: engine
status: host-proven
commits: [05d6d5ee, 575bbc4d, 0284e234, 78319f78, 4ba13a97, 3546ab16]
files: [src/core/animtree.cpp, src/core/movement.cpp, src/core/me_parkour.cpp, tests/unit/test_me_sp01_vita.cpp, tools/pc_function_bench/cases_anim.py]
games: [Mirror's Edge]
---
## Problem
On the PC, some clips move her: a grab at nothing, the kick on a policeman from above, the landing of an air barge, a death. In
ours she stayed on the spot, or a list of moves gave the movement back one by one. A policeman who strikes also stayed on the
spot: his arms play a clip of their own, and his body lost the 75 units forward of `MeleeStart`.

## Cause
Three rules of the PC were missing.

1. `AnimNodeBlendPerBone` gives the movement of its clips to its parent (0x00cf8d40). When only one child has a movement, it
   goes on whole. When both have one, the share of the second child in the root bone decides. Ours used the weight of the second
   child, and when both children forwarded the same pose with this weight at 1, it counted the movement with a weight of 0. That
   is the usual state of the node `IgnoreRootTransformation` of her tree. The second child is not asked at all when the first
   one has the whole weight of the node (0x00cf8db7).
2. `APawn::CalcVelocity` (0x00efc460) takes the movement of the clip in every physics, `PHYS_Flying` too. Ours only flew her in
   the moves that it knew.
3. A clip node with `bIgnoreRootOffset` takes the place of the first frame off its pose (0x00d052d0). The movement
   (0x00d03200) is that pose less the last place as it is in the clip, so the first place comes off again at each tick. The two
   nodes of the slot `Custom_Canned` have the setting, and `die` does not start at 0.

## Change
- `root_shares` in `animtree.cpp` is the rule of the PC, for the plan of a pose and for the pose built at once.
- `me_fly_with_clip`: when no other code moves her, a clip in root motion mode 3 gives her its speed in `PHYS_Flying`, with a sweep.
- Before the clip has moved her for the first time she flies on with the speed that she has, as on the PC (0x00efc460 without
  root motion). She stood still for that tick, and the kick was 3.5 too high.
- `clip_root_motion` reads `bIgnoreRootOffset`.
- `SetRootBoneAxisOption` is a native now (commit 575bbc4d): without it, a death on her feet drifted on after its clip.
- Removed: `recover_slot_root` and its list of moves (roll, stumbles, kicks), and the special case of the missed disarm (3546ab16).

## Why it is safe
There is no name of a move or of a clip any more. A clip moves an actor only while its script asks for it (`RootMotionMode`).
The sweep of the flight stops her at a wall and on the ground, as for any other flight. **It moves the game, as on the PC.**

## Proof
PC recordings of 24 Dec 2026 (30 Hz, same calls and same floor, `reports/body-moves-pc`) against our host. MEASURED:

| Case | PC | Ours | Before |
|---|---|---|---|
| Missed disarm | 45.54 forward | equal, .1 | 0 |
| Death on her feet | 62.52 to her right | equal at 8 ticks, .1 | 0 |
| Death crouched | 88.88 to her right | equal at 5 ticks, .1 | 0 |
| Landing of an air barge | 133.78 forward | equal at each tick, .1 | 0 |
| Kick from above | 141.59 forward, 180.63 down (tick 50) | equal at each of 50 ticks, .2 (1.5 to the side) | 0 |

- Bench case `mask_pose` (0x00cf8d40 with the root, 4,000 inputs, both children with and without movement): the same, but for
  the last bits. With the old weight of the node 825 inputs differ.
- `me_edge_a_policeman_lunges_at_her_as_on_the_pc`: from 135.4 units, his place equals the PC's within 0.1 for 20 ticks, and she
  loses 40 health at tick 20. With the old weight he does not move and does not hit her.
- `me_edge_a_policeman_strikes_again_as_on_the_pc`: the same policeman of `Rooftop_Action` at the same place as on the PC. He walks
  up from 206 units (PC 207) for 22 ticks (PC 22), and strikes 78 ticks after his first blow. The PC takes 76, twice. The script asks
  for a blow on a timer with a random part: ours takes 75 to 78, by the tick of the start. With the old weight he does not walk up.
- A death still gives a new pawn on tick 91, as on the PC. Beside a door she stays on her side of it.
- 222 cases of the player and of the policemen: 218 pass, 2 red and 2 skipped. All four are the same in the list of the merge
  lane for 0ab7bc97 (`me_fall_death_sp00_first_gap`, `me_walking_sp00_plank_edge_and_railings`).
- `me_flight_policemen_turn_at_the_speed_of_their_template` asked for more than 10 turns at 2000. There are 6 in its time now, and
  still none at 1500, so it asks for more than 4. Its question is the speed of a turn, not how many there are.

## Limits and reuse
- After that blow he ends 0.8 further forward than on the PC: he moves once more in the tick in which she flies off. Cause not known.
- Host only. Not played on the console.
- The pose does not use `bIgnoreRootOffset` yet, only the movement. An axis that carries her is locked in the pose anyway.
- A flight does not look for an edge, on the PC neither: a clip that goes past a roof takes her past it. READ in the code, not played.
- When both inputs of a nested mask move and none is whole, our shares are normalised a little differently.
- The kick is compared for 50 of its 67 ticks: then the next policeman stands in her way, and he is not at the same place in both.
- The ladders and the fall from a beam still read their clip themselves (`MeParkourInput`). The pull up and the corner of a shimmy
  [no longer do](rule-native-clears-the-empty-argument.md).
- For another UE3 game: rules 1 and 2 are those of the engine. Check first that its `AnimNodeBlendPerBone` has the same code.
