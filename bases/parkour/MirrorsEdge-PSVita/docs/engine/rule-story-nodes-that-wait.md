---
title: The first checkpoint event, the focus track and the end of the tutorial follow the PC
kind: rule
scope: game
status: host-proven
commits: [b18526ba, ed4de210, bdf89b5d]
files: [src/core/me_sp01.cpp, src/core/matinee.cpp, src/core/matinee.h, src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
Three nodes of the levels did less than on the PC:

- `SeqEvt_TdCheckpointActivated` was not sent when a map starts. The opening scenes of chapters 3, 5 and 9 (`IntroCS`)
  wait for it.
- `TdInterpTrackDOFFocusDistance` (6 objects in chapters 3, 4, 6 and 9) was dropped.
- `SeqAct_TdTutorialCompleted` ended one tick after its start and sent nothing.

## Cause
- Only `SeqEvt_TdCheckpointLoaded` was sent by the start. After a death the script sends both by itself
  (`TdSPStoryGame.TriggerEventsOnLevelReload`), so only the first start was wrong.
- The focus track and the end of the tutorial had no rule.

## Change
- The start sends both kinds, in the order of the events of the checkpoint (LoadMap, 011C6A70). A Continue at another
  checkpoint clears both for the first one.
- While an action with a focus track is active, `bAnimatedFocusDistance` of the display is set (01213E00) and at the end it
  is cleared (01213E50). Each update calls `SetFocusDistance` with the curve, never under 0.1 (01214E60, 01213D30). The look
  ahead of the display then finds nothing, as on the PC.
- The end of the tutorial waits for `bFinished` (0125EB50), which the script sets when she stays in the tutorial. Its output
  then shows the level again (00E07F60).

## Why it is safe
In the prologue and chapters 0 and 1 the first event has no link, so nothing changes there. The focus track is in no map of
these chapters. The end of the tutorial is in chapter 0 only.

## Proof
Read on the PC; run with the classes of the game on the host:

- An action of one second with a curve from -50 to 400 gives 62.5, 175, 287.5 and 400. The flag is set from the start to the
  end, and after a Stop. With a curve from -4000 the value stays at 0.1. Before, nothing was set.
- The end of the tutorial stays active until `OnStayInTutorial`, then its output is sent. Before, it ended after one tick
  and sent nothing.

The links of the events were read in the maps of all chapters.

## Limits and reuse
The start of chapters 3, 5 and 9 was not run with this change: the chapters after 1 are paused. The blur itself is not
drawn. The PC gives the player as `Originator`; ours keeps the checkpoint, because the filter of the events reads it.
