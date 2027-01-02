---
title: The lens focuses by itself on a near thing, with the values of the PC and a key of its own
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [6c9a9830]
files: [src/core/me_fade.cpp, src/core/me_fade.h, src/core/me_world.cpp, src/vita/me_main.cpp, src/vita/render.cpp, tools/me_path_view.cpp]
games: [Mirror's Edge]
---
## Problem
On the PC the far view gets blurred when she stands still with her eyes on something near, and what a hit leaves of its
blur goes away at once. Ours did the first too early and the second too slowly.

## Cause
The script `TdHudEffectManager.UpdateDOF` does both on the values of the lens in the chain Startup_INT.FX_PostProcess. It
runs in our script engine too. But `me_give_screen_effects` builds that chain by hand and left two values at those of
the class: `AutofocusMaxDistance` 400 (chain 150) and `AutofocusSpeedDown` 1.5 (chain 6).

## Change
The two values of the chain. What the PC does with them, read in the script:

- faster than 300 units a second: no blur, it goes away by 6 a second;
- the crosshair on a thing nearer than 150 units: the blur grows by .5 a second, up to 1 below 75 units and less above;
- while a scene moves the focus (`bAnimatedFocusDistance`): blur 1 at the distance of the scene.

The lens runs by default during a hit or slow time. Only `near_focus.flag` enables it in the other cases.
Both uses share [the hit pass](rule-hit-pictures.md).

## Why it is safe
With both keys off the values are not read and nothing is drawn, as before. The two values change nothing but the lens.

## Proof
`me_hurt_pictures_over_time`, on the classes and scripts of the game. Each kind of hit with the values of its class (all
eight are loaded as on the PC), one frame as in the game: script, then native part.

| Hit | In, hold, out (s) | Strongest | Whole picture blurred, her hands too (s) |
|---|---|---|---|
| bullet | .03 .25 .15 | .95 | .27 |
| taser | .2 .7 2.5 | 1 | 1.13 |
| electric fence | .2 .7 2.5 | .75 | 1.13 |
| explosion | .2 .7 2 | 1 | 1.07 |
| landing | .2 .12 .75 | 1 | .27 |
| blow | .06 .3 .85 | 1 | .50 |
| flash grenade, far | .2 1.5 3 | 1 | 2.07 |
| flash grenade, near | 1.2 3 5 | 1 | 4.03 |

The focus goes to -500, so nothing stays sharp until it comes back. For the bullet the values are those read in the PC
program at 3, 7 and 12 ticks. At the end the blur is 0, as in the PC at rest. The near focus: 1 after two seconds, 0 a
sixth of a second later. Each key alone and both.

How often in play, COMPUTED on a recorded play of chapter 1 on the PC (545 s without scenes; 133 s of them slower than 300
units a second, every quarter of a second looked at in our cooked scenes, `me_path_view --depths`). A quarter of the slow
time is not counted: three of the nine scenes were not at hand. Characters and doors that move are not in it.

| Values | Lens on | Something visibly blurred | A tenth of the picture or more |
|---|---|---|---|
| of the PC | 21 s, 30 times | 7 s | 5 s |
| of the class, ours before | 63 s, 44 times | 24 s | 20 s |

Most often she faces a wall that fills the picture: nothing lies 400 units behind it, so the lens costs and shows nothing.

Cost, COMPUTED: that of the lens in rule-hit-pictures, .6 ms while it blurs, and the depth of the scene stored (2 MB a
frame).

## Limits and reuse
No picture of the PC with the near focus was compared; not measured on the console, not played. The other values of the chain
(glare .15, blur of a run .6, focus 1600) are the ones we use. The chain of the PC also holds effects that ours does not: the
explosion, the slow time, the long fall, the laser, the scope and the second flash. They are not drawn.
