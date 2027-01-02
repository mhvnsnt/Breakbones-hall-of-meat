---
title: A sign keeps its translation when the subtitles are off
kind: rule
scope: game
status: host-proven
commits: [48397a63]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/me_hud.cpp, tools/pc_function_bench/cases_kismet.py, tests/unit/test_me_captions.cpp]
games: [Mirror's Edge]
---
## Problem
In a French game with the option for subtitles off, the text that translates a sign on a wall never came. The PC shows it.

## Cause
`USeqAct_TdTriggerSubtitle::Activated` (0x0125f060) compares the language of the game with INT and hands the result to
`FSubtitleManager::SetSubtitle` (0x00f94e60). With that flag the record is kept although the option is off, and the drawing
(0x00f95ad0) shows it. Ours returned at once when the option was off, and the HUD hid everything.

The second difference was found on the way. Of two signs with the same priority the PC keeps the first one on the screen
(0x00f95a47 asks for a higher priority). Ours took the last one. All signs of the game have the priority 0.2.

## Change
`Kismet::Subtitle::translation` holds the flag. `Kismet::trigger_subtitle` keeps the sign in every language but English, and
`MeHud::sync_captions` shows only such a sign when the option is off. Voices stay hidden. A sign that is asked again keeps
its place among the others.

A player sees it: a French game without subtitles now shows the 36 sign texts of the campaign.

## Why it is safe
In English nothing changes but the order of two signs within five seconds of each other. With the subtitles on, French is the
same as before.

## Proof
Bench case `sign_subtitle`: 4,000 inputs, flag, priority, wrap and lines the same. The end of a line differs by one unit in
the last place on 23 of them, because ours keeps a length and not an end. Without the rule for the language the case is red
on 2,058 inputs. The unit case `me_captions_component_action_arbitration_stop_skip_and_corrupt_fallback` has a sign in
French and in English with the option off, a voice beside it, and two equal signs. It is red with the old order, with the
old test of the option, and when the voice is shown.

## Limits and reuse
On the PC a first line that does not start at 0 is lost. No sign of the game has one, so ours still shows it later. The PC
gives the place of a sign that has ended to the next one, so a third equal sign can come before the second. Ours does not.
