---
title: The fades of the HUD are drawn in the final colour pass, and a respawn opens from white
kind: rule
scope: game
status: host-proven
commits: [fd48e54c, 6faff3e7, c9f30ac7, 79be5cae, 9af4da7a, c69e3774]
files: [src/core/me_fade.cpp, src/core/me_fade.h, src/core/me_sp01.cpp, src/core/kismet.cpp, src/vita/render.cpp, shaders/grade_w1_lut_fade_f.cg, tests/unit/test_me_fade.cpp, tests/test_fade_shader.py]
games: [Mirror's Edge]
---
## Problem
The PC opens a respawn, a chapter and many cuts from white. The port showed none of the 124 fades of the story: a death
ended in black, a chapter and a menu restart in a cut.

## Cause
Four links were missing, and each one hid the next.

1. `LocalPlayer.PlayerPostProcess` was empty. `TdHUD.PostBeginPlay` looks there for the effect `FadeInEffect`, found
   nothing, and every fade function of the script returned at once.
2. `ATdHUD::TickSpecial` (0x012679D0) moves the fade each tick. Its fade part was ported as a script native, and counted as
   done, but nothing called it.
3. `SetVectorParameterValue` dropped the colour.
4. No renderer read the result.

## Change
- The player gets a post-process chain with that one effect. The scripts of the game then do the rest: colour, time,
  direction, delegate.
- The HUD tick moves the fade by min(0.066, dt) / time, and the opacity is 1 - t²(3 - 2t) (0x01267330).
- `grade_w1_lut_fade_f` is the final colour pass with the material `FadeInEffect` after the grade. It replaces the normal
  program only while the opacity is above 0. HUD, subtitles and menus come later and stay clear, as on the PC.
- The reload of a respawn starts one tick later than its request, behind a full white picture that also covers the HUD.
  The PC plays a white movie there. The `LOADING` frame stays on top.
- Restart in the menu calls the function of the game, `RestartFromLastCheckpoint`: 0.5 s to white, then a death. The game
  goes on during that time.
- The reload comes before the world tick (0x011c8150), so the new pawn already moves in its first frame if the stick is held.
- A saved checkpoint opens from black in 1.0 s: the PC enters it through `LoadMap`, and a new HUD sets no colour.
- `SeqAct_TdFadeEffect` ends when the HUD calls its delegate (0x01258DA0), not after its own time.

`white_fades_off.flag` (`ME_WHITE_FADES_OFF` on the host) gives the old picture and the old order of a respawn.

## Why it is safe
- With the switch on, every value of every actor is the same as before the change, in 3 routes of Flight, 17,000 ticks
  each. With the fades on, every actor but the HUD is the same. Both were compared with levels that arrive at once: on the
  host the tick in which the music of the chase arrives depends on the load of the machine, in the old program too.
- The effect is stored natively in the chain, so the store is reported to the collector (`tools/reference_stores.py`).
- No screen stays covered: 159 checkpoints of chapters 2 to 9 were started and watched for 15 s (`covered` rows of
  `me_campaign_play`): none. Five of them stop for older reasons, with or without the fades.

## Proof
`tests/unit/test_me_fade.cpp` compares each tick with values of the PC scripts and of a recorded play.

| Case | PC | Port at 30 ticks a second |
|---|---|---|
| Death | 0.1 s, white during the reload, 1.0 s from white | same |
| Restart in the menu | 0.5 s to white, then a death | same |
| Start of the Prologue and of Flight | 4.0 s from white | same |
| Saved checkpoint | 1.0 s from black | same |
| Office, skipped cutscene | white 1.12 s after the checkpoint, back at 1.33 s, control at 1.62 s | 1.07 s, 1.30 s, 1.63 s |
| Every time, direction and colour of the 124 nodes | curve of 0x01267330 | same within 0.002 |
| Restart in the training | black in one tick, 0.4 s back | same |

A bag that is picked up has a blink too, white, 0.06 s and 0.4 s (`TriggerPickupFlash`). It runs through the same path;
no test plays it.

`tests/test_fade_shader.py` evaluates the text of the shader against the nodes of the material.

## Gain
Not a speed change. The program has 27 primary instructions instead of 13, with the same 4 texture reads. By count this is
about 2.1 ms of GPU time at 222 MHz, only while a fade shows, and nothing at other times. No time was measured on the
console.

## Limits and reuse
- Not seen on the console yet: the pictures of the fade are computed on the host.
- The PC sleeps 1.0 s in each respawn. The port does not: its reload is longer than that (6.1 s in the Office on
  23 December 2026), and it stays white for as long as the reload takes.
- The death effect came later, see [its entry](rule-death-goes-dark-in-three-seconds.md). The other effects of the chain are
  still missing (`TdHUD.TickSpecial` in `me_native_gaps.cpp`).
- `bUseRealTimeFade` gets game time. Only the blinks use it.
- To reuse for another UE3 game: give the player the post-process chain first. Scripts that find no effect fail in silence.
