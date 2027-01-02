---
title: Save the profile without stopping the frame
kind: perf
scope: engine-in-game-file
status: vita-measured
commits: [4cfcb79a]
files: [src/core/me_save.cpp, src/core/me_save.h, src/core/card_writer.cpp, src/core/card_writer.h, src/core/thread_layout.cpp, src/core/thread_layout.h, src/core/me_hud.cpp, src/core/me_hud.h, src/vita/me_hud_gxm.cpp, src/vita/scene_app.cpp, src/vita/me_main.cpp, tests/unit/test_me_save_hud.cpp]
games: [Mirror's Edge]
---
## Problem
At each new checkpoint of a chapter, the frame that reached it wrote the profile to the card. No trial could show it: an
automatic run had no save folder.

## Cause
`scene_app.cpp` called `save_me_profile` on the game thread. For 144 bytes that is a file written and synced, the old one
read, the backup written and synced, two removals, two renames, and a sync of the whole device. The time on the Vita is
not measured. The frame record counts it in `hud`.

## Change
- `save_me_profile_later` checks the profile and makes the bytes in the frame of the checkpoint. A thread does the card
  work (`CardWriter`, thread `amr_card`). It never reads the live profile.
- One save is with the card and at most one waits. A newer one takes the place of the waiting one.
- `take_me_profile_receipt` tells the game when a save has ended. The HUD shows its panel when the file is there, or
  "SAVE FAILED" for four seconds. A failed checkpoint save was silent before.
- Leaving the story or the tutorial waits up to five seconds for the card, and the next screen shows a failure.
  `save_me_profile` (options, end of a chapter) and `load_me_profile` wait too, so an older save never lands on a newer one.
- When those five seconds are not enough, a reader (`load_me_profile`, `load_me_settings`) takes the save that still
  waits for the card, not the older file. MEASURED: with a card slowed by 7 s (`AMR_CARD_DELAY_MS`, host only), a new
  chapter read back the place of before, and Continue would have gone there; the right place reached the card later.
- An automatic run saves too, in `route-save` under the data folder, never in the folder of the player.

## Why it is safe
The steps on the card and their order are the same as before. The backup is complete before the first file is removed, so
at any moment one of the two loads. `sceIoSync` on `ux0:` stays: the sync of a file covers its bytes, and nothing we have
proves that it covers the names after a rename.

When the console goes to sleep by itself, `sceKernelPowerLock` holds it off during a save. A program cannot stop the sleep
that the player asks for. The save goes on when the console wakes, and one that fails is tried once more.

## Proof
`tests/unit/test_me_save_hud.cpp`, with a fault or a stop injected before each of the 10 steps on the card:
- `me_save_checkpoint_leaves_the_card_to_another_thread`: two more checkpoints while the card holds the first. No step on
  the game thread, the last one wins, the backup is the one before, and a later change of the live profile is not in it.
  Red with `ME_SAVE_INLINE=1`.
- `me_save_menu_save_comes_after_the_one_of_the_checkpoint`.
- `me_save_a_reader_gets_what_a_slow_card_does_not_have_yet`.
- `me_save_full_card_keeps_a_profile_and_tells_the_player`: the card refuses at each step.
- `me_save_profile_loads_after_the_program_ends_at_any_step`: the process ends at each step, and the old profile loads.

## Gain
Host: not measured. The log has one line per save, `profile saved checkpoint= card_ms= thread=`.

### Vita, trial 12
MEASURED, trial 12, run 2, 24 December, 2,700 ticks from the checkpoint `Office_AfterCS`, three launches with `save_inline.flag` and `log_inline.flag` and
three without. The spread is the largest difference between launches of the same arm. A change under twice the spread is
"not proven". The two changes were measured together: this one and [the log thread](perf-log-thread.md).
The card took 374 to 442 ms for the save of the checkpoint `Office_AfterCS`.

| Figure | Before | Change | Spread |
| --- | --- | --- | --- |
| First picture, profile saved at the checkpoint | 801 to 831 ms | 148 to 149 ms | 30 ms |
| Worst second | 4.8 to 6.9 FPS | 23.5 to 23.6 FPS | 2.1 FPS |
| Time under 20 FPS | 3.2 to 3.3 % | 2.2 to 2.4 % | 0.2 % |
| Whole window, picture interval, p90 | 36.25 ms | -0.28 ms | 0.13 ms |
| Frames 1680 to 1700, time on screen, total | 911 ms | -47 ms | 1 ms |
| Whole window, tick, median | 18.76 ms | +0.27 ms | 0.11 ms |
| Frames 201 to 2699, tick, total | 47,744 ms | +1,154 ms | 343 ms |
| The same frames, time on screen, total | 84,103 ms | -51 ms, not proven | 178 ms |

The tick pays 0.27 ms in the median for the two changes. The time on screen does not. HYPOTHESIS, not measured: the log is
handed over line by line and `CardLog::write` empties its buffer to the card each time, where the old way wrote 16 KB at a
time. To be tested alone, with its own arm.

### Code that only the console runs
Every branch for the console that this change and the log thread added, read once more on 24 December. No comparison with
the PC runs them. "Ran" means trial 12: 30 launches and the whole Flight twice, no crash, every save `tries=1`.

| File | Branch | Trial 12 |
| --- | --- | --- |
| me_save.cpp | `sceKernelPowerLock` before a save: the console does not go to sleep by itself | ran, its answer is not read |
| me_save.cpp | `sceKernelPowerUnlock` after it, on every way out | ran, its answer is not read |
| card_writer.cpp | `_GNU_SOURCE`, for `funopen` | compiles only |
| card_writer.cpp | the end: wait for the thread, delete it, where the host joins | not known: the program may leave first |
| card_writer.cpp | `entry`, the first function of the thread | ran |
| card_writer.cpp | `start`: make the thread and start it. When either fails, the job runs on the caller | ran, a failure did not happen |
| card_writer.cpp | `funopen`, where glibc has `fopencookie`: the log is handed over in `print` | ran |
| card_writer.h | the number of the thread and `entry`, where the host has a `std::thread` | ran |

The two steps on the card that a test can stop (`me_save_step`) are under `ME_HOST_CHECKS`: the console has no trace of them.

## Limits and reuse
**Closing the game with a save still waiting** (READ in `me_main.cpp`, not tried on the console). After a normal exit the
program does not end: the thread that writes goes on and the save reaches the card. The end after an error and the end of a
recorded route wait up to 5 s for the saves, then up to 10 s for the log. Closing the game from the LiveArea stops the
program and this code gets no notice: a save that still waits is lost, and the one before stays whole (on the host, with
the program killed during a write).
`save_inline.flag` brings back the save in the frame. The panel comes later than before by the time the card takes.
On the Vita the pause menu still saves on the game thread, where nothing moves.
