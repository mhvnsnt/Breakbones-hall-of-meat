---
title: The end of the training waits for the answer of the player
kind: rule
scope: game
status: host-proven
commits: [2f1f5f31, aa4c0d5b]
files: [src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
The question at the end of the training, stay or go to the main menu, had no effect: the action ended at once, without
an output.

## Cause
SeqAct_TdTutorialCompleted is an action that lasts. Its update had no code of its own.

## Change
The update answers `bFinished`, which the script sets when the player stays. The end of the action then raises its
outputs when `bAutoActivateOutputLinks` is set.
aa4c0d5b (the same patch as bdf89b5d, `rule-story-nodes-that-wait.md`) brought the wait and always sent the output. 2f1f5f31 added the
condition. The proof below is of both together.

## Why it is safe
Only the training has this action.

## Proof
MEASURED, tools/pc_function_bench, case `tutorial_completed`: 0x0125eb50 with the end of an action 0x00e07f60, 4,000
inputs, same bit for bit. MEASURED, tests/test_me_menus_play.py: both answers with the real question.

## Limits and reuse
The test starts the action itself; nobody ran the whole training to it on the host.
