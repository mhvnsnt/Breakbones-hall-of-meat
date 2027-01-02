---
title: A state goes on after the call that pushed another state
kind: rule
scope: engine
status: host-proven
commits: [0164d51c]
files: [src/core/vm.cpp, src/core/vm.h, tests/unit/test_vm.cpp]
games: [every UE3 game]
---
## Problem
In the Office a policeman ran to his place, fired one round and turned his back. He got his move order a second time in the
tick it ended, walked on, and stopped firing for 1.3 s.

## Cause
`PushState` kept the start of the statement that was running. When the pushed state ended, the statement ran again: every
`MoveToTarget` in the code of a state was made twice.

## Change
- The PC (`UObject::PushState`, 0x0114eb60) keeps the live code pointer of the state frame. It is already past the call and its
  parameters. `PopState` (0x0114ee10) puts it back.
- `StateFrame::running_ip` points at the position in the running statement. `push_state` keeps that position.
- `replaced()` clears it as soon as a label, another state, a push or a pop gives the state a new position.

## Why it is safe
- Outside running state code the pointer is null and the old value is used: it is already the next statement.
- A state that waits (`Sleep`, `MoveTo`) loses the wait when another one is pushed, as on the PC, and goes on after it.
- No allocation. One store before and one after each statement of state code.

## Proof
- Red before, green after: `vm_state_goes_on_after_the_call_that_pushed_another`,
  `vm_state_goes_on_after_an_errand_that_was_replaced`.
- Green before and after: `vm_state_pushed_during_a_wait_drops_the_wait`, `vm_goto_state_over_a_pushed_state_starts_again`,
  `nc_push_pop_state` (one level, all levels).
- Office, second squad, 24 seeds before and after, against 7 recordings of the PC. She stands still at 52 to 58 m.

| | PC | Before | After |
|---|---|---|---|
| Third man, first burst | 3 to 5 rounds | 1 round in 23 of 24 | 3 to 5 rounds in 24 of 24 |
| Second man, ticks before his second burst | 25 to 47 | 6 to 14 in 20 of 24 | 22 to 36 |
| Her death, ticks after the squad appears | 205 to 249 | 198 to 254 | 195 to 245 |
| Rounds that hit | 21.5 % of 246 | 25.3 % of 738 | 24.1 % of 787 |

- Standing still at the start of the Office, 8 seeds: 6 first hits of 8 inside the times of the PC (13.47 to 15.33 s) before
  and after; deaths 15.77 to 16.57 s (15.50 to 16.57 before, PC 15.30 to 16.47).
- Same scene at Chase: the same first hit and the same death on each of 8 seeds. Lift, 48 seeds: 34.6 % of the rounds hit,
  34.3 % before.
- Flight with deaths, seed 1: 24 orders of `ScriptedMoveTo` were given again in the tick they ended, 0 after.
- The 67 movement cases of Faith pass. 73 policeman cases and 217 scene cases: the same results as before.
- Whole Flight, seeds 1 to 3, and the route with deaths: to the end.
- Prologue, 20 s from each of 9 checkpoints, seed 1: seven tables are the same to the last row, the patrol among them. Cops: the
  same rounds and hits. Rooftop: a policeman goes on to `Advance` in the tick his order ends; she dies at tick 464, 538 before (one
  seed, not compared with the PC).
- Cost on the host: Office fight 103.4 to 102.5 thousand million instructions (-0.8 %), lift fight the same. A tick of the Office:
  2.094 to 2.091 million. Not measured on the console.

## Limits and reuse
- Every direct call of `PushState` in the scripts of the game is a statement of its own. None is inside an expression.
- A function called inside a condition that changes the state: the PC then jumps with the offset of the old state in the new
  one, ours goes to the new label. Whether a script of the game does this was not settled.
- The first hit of the Office still comes at 106 to 192 ticks, on the PC at 152 to 193. By chance 9 times in 100 with 7 recordings.
- It does not explain the men who slide along an obstacle for 60 ticks: the slide is the same after the repair.
