---
title: Write the log on another thread
kind: perf
scope: engine
status: vita-measured
commits: [af3d4643, a72d86fe, 2e98745d, 29bb735c, 88bd0e59]
files: [src/core/card_writer.cpp, src/core/card_writer.h, src/vita/me_main.cpp, src/automation/vita_route.h, src/automation/me_route.h, src/automation/report.h, tests/unit/test_me_save_hud.cpp]
games: [Mirror's Edge]
---
## Problem
Frame 1687 of the Office route spent 6.2 to 7.7 ms in its log lines (trial 8, runs A1 to A3, field `logging`).

## Cause
Every build opens `boot.log`, the release too. Its 16 KB buffer went to the card on the game thread when it was full, and
at some lines. In 1687 the line `SP01 live checkpoint` emptied it.

## Change
`open_card_log` returns an ordinary `FILE*`, so no caller changes. Its write function copies the line to memory. The
`CardWriter` thread writes all that has come since its last write.

A line that may be the last one waits for the card: those with "failed", up to one second, and those of `report`, which
are printed between stages and when an error ends the program. `fclose` waits for everything.

An exception that nobody catches and an abort write the last lines before the program ends (`keep_last_lines`). A fault of
the processor ends it without a word.

Lines are gathered. The first one waits up to 250 ms for more (`card_log_gather_ms`), then all go to the card in one write.
The wait ends early when 16 KB have come, when another job such as a save is posted, and when somebody waits for the card.

## Why it is safe
Lines keep their order: one lock orders the prints, one thread writes. If the card stops, the game waits once 1 MB is
pending, instead of filling the memory.

## Proof
`card_log_prints_without_the_card_and_loses_no_line`: 3,000 lines, one of 5,000 characters and one without an end are
printed while the card is held. Nothing is on the card then, and the whole text after.

`card_log_gathers_lines_and_never_keeps_them`: two lines stay off the card while the wait lasts. A wait for the card, a job, a
full block, the time and `fclose` each bring them there. `card_log_keeps_the_last_lines_of_a_program_that_dies` sets the wait
to 60 seconds: an abort and an exception, on the game thread and on another one, still leave the last line on the card.

## Gain
Host: not measured. COMPUTED from the record: up to 6 to 8 ms of frame 1687.

### Vita, trial 12
MEASURED, trial 12, run 2, 24 December, 2,700 ticks from the checkpoint `Office_AfterCS`, three launches with `save_inline.flag` and `log_inline.flag` and
three without. The spread is the largest difference between launches of the same arm. A change under twice the spread is
"not proven". The two changes were measured together: this one and [the save of the profile](perf-profile-save-thread.md).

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

The field `logging` of frames 1680 to 1700 goes from 6.7 to 8.3 ms to 3.0 ms in total.

The tick pays 0.27 ms in the median for the two changes. The time on screen does not. HYPOTHESIS, not measured: the log is
handed over line by line and `CardLog::write` empties its buffer to the card each time, where the old way wrote 16 KB at a
time. To be tested alone, with its own arm.

The gathering is not measured yet. `log_lines.flag` sends each line at once, as in trial 12.

## Limits and reuse
`log_inline.flag` brings back the old way. What a program that dies leaves:

| End | Lines on the card |
| --- | --- |
| A message with "failed", an exception that `main` catches | all |
| An exception that nobody catches, on any thread | all (`keep_last_lines`) |
| `abort` on the game thread | all |
| `abort` on another thread, a fault of the processor, a hang that the player ends | not the lines of the last 250 ms |

A fault ends the program at once and no code of ours runs. To hunt for one, use `log_wait.flag`: the game waits for the
card on each line, so the last line printed is on the card. It costs frame time, so no time of such a run counts.
`log_inline.flag` does not serve for this: it keeps up to 16 KB in its buffer.

### The table of an automatic run
Trial builds write a row of `flight.tsv` at each checkpoint, each change of zone and every 1,800 ticks. The game thread counted
the actors and then waited for the card: 14 to 60 ms per row, once 167 ms (MEASURED by the lane of the long pictures, trials 12 and
13). A player never has that time, and it fell on the changes of zone, which these trials judge.

Now the thread of the card writes the rows, each at once (`open_card_log` without `gather`), so a crash finds them there. The counts
stay in the tick. The column `count_ms` says what they took, -1 on the host. The time left on the Vita is not measured yet.
`log_inline.flag` brings back the old way here too.

A run counts as passed only when `fclose` has found every row on the card. `card_log_table_sends_each_row_at_once`: three rows
arrive one by one while the log would wait 60 seconds, and a full card makes `fclose` fail.
