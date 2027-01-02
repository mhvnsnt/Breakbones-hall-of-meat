---
title: Own rule, unseen - a pedestrian whom nobody sees walks one tick in four
kind: perf
scope: engine
status: host-proven
commits: [9fe42d88, 6c3bcece]
files: [src/core/crowd.cpp, src/core/crowd.h]
games: [Mirror's Edge]
---
## Problem
At the start of the Flight 37 people walk in the street far below. Nobody is in view at 22 of the 24 cameras of the PC route, and the walk costs
1.0 to 1.5 ms of the game thread on the Vita, COMPUTED.

## Cause
The PC moves everybody in each tick, seen or not (performPhysics, 0x00fc0240).

## Change
This is our own rule. The PC does not do it.
- Unseen: farther than 20 m from the eye and from the player, outside a cone ten degrees and 500 units wider than the picture, and in no
  picture of the last second.
- He then makes one step in four ticks, a quarter of the people in each tick. What pushes him is asked once. His speed, its braking, his way
  and his turn advance for the four ticks.
- Nothing of the rule is kept beside the world. The tick that is his comes from the frame of the world and the number in his name. The ticks he
  waited are in AwareUpdateFrameCount, his own count of ticks without a search, which is 0 after every step. A first version kept both in
  a table of crowd.cpp. That table is renewed when a level brings classes, so people walked in other ticks when levels came in slices.
- crowd_slow.flag or ME_CROWD_SLOW=1 brings the walk of the PC back, together with the old search.

## Why it is safe
- Nobody is seen to jump. Whoever was drawn makes every step from the next tick on, whatever camera drew him. When he comes near or into
  the wider cone, he first makes up for the ticks he waited. If a picture had him before that, he goes on from where he stands.
- Near the player everybody walks in each tick, so what touches her is unchanged. A pedestrian blocks nobody.
- People who are laid on the ground count their ticks for it, so they are left out. No spawner of chapter 1 has them.
- Goals, actions and deaths go by time and not by ticks.

## Proof
me_sp01_kismet_ai_flight_crowd_unseen, start of the Flight, 600 ticks, against the walk of the PC: way 50,872 against 49,852, moves 5,535
against 22,124, 37 people in both, at most 10 people moving in one tick. The longest step is 10.7 units unseen and 2.8 once drawn. The PC walk has 2.6.

me_sp01_kismet_ai_flight_crowd_unseen_keeps_nothing_beside_the_world renews the tables in the middle of a run: the same places to the bit.
With ME_CROWD=1, me_flight_block_equals_one_flush_before_the_lift and _above_the_lift: the same world with levels in slices and in one flush.

The gap to the run that makes every tick, from the same start, MEASURED once on the 37 people when they come back into the view:

| Unseen for | Median | 9 in 10 under | Largest | People who are in both runs |
|---|---|---|---|---|
| 4 ticks | 0.0 | 0.4 | 0.5 | 37 |
| 60 ticks | 0.2 | 2.0 | 3.9 | 37 |
| 300 ticks | 1.2 | 6.9 | 207 | 36 |
| 600 ticks | 4.5 | 11.5 | 78 | 34 |

In units, one is a centimetre. The large ones stand to the side of their way; why is not looked into. This is no jump: he is away from the
picture and farther than 20 m while it grows.

## Gain
Host: instructions MEASURED on the Mac, nobody in view. Vita: not measured, COMPUTED with 4.77 ms per million.

| 37 people, start of the Flight | Before | After |
|---|---|---|
| The walk | 201,901, 0.96 ms | 88,000, 0.42 ms |
| All that the people add to a tick | not measured the same way | 146,500, 0.70 ms |

With the phase taken from the world, on me/gameplay-g14: 93,600 for the walk against 88,200 before it, and 1,926,000 against 1,924,800 for the
whole tick.

The goal was 0.40 ms for the walk: missed by a little. The rest is the actor loop, the touch index, their spawners and scripts.

## Limits and reuse
Not timed on the Vita. In the station and at the plaza people are often in view and gain little.
The method serves any cosmetic actor: seen lately, near, or in the view means every tick.
