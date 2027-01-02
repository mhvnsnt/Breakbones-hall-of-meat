---
title: A later chapter on the card is found by its own table
kind: platform
scope: engine
status: host-proven
commits: [1c6ef17b]
files: [src/vita/me_chapter_table.h, src/vita/me_main.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
MEASURED on the Vita on 27 December 2026 with 75f36199 and its packages of chapters 3, 7 and 9, all read back equal: a route of
chapter 9 stops the program a few seconds after the start, before the first picture (data abort). With the menus these
chapters are not offered.

## Cause
READ in the dump and in the code: `render_story` reads `chapter_for_id("SP09")`, which is null (`lookup`, r0 = 0x60).
The program describes SP01a, SP01b and SP02 only. The other chapters are described by `<chapter>/chapter.tsv`. The start read
that file for the chapters of `installed_chapters()`, and that function dropped each chapter without a description. So the
file of chapters 3 to 9 was never read. The host players take the table on their command line and did not see it.

## Change
- `chapters_on_card` (me_chapter_table.h) replaces `installed_chapters`. A chapter that the program describes counts as before. Another
  one counts when its folder has `chapter.tsv`, or when its pack is there.
- `describe_chapter` reads the table and then asks for the description. Without one the chapter is refused with a reason in
  boot.log, like a chapter of another build.
- a route whose chapter is not on the card is refused with a message.

## Why it is safe
Nothing changes for the prologue and chapters 1 and 2. The two functions run on the PC as on the Vita.
`src/core` is not touched, so the revision of the collision and the cooked chapters stay valid.

## Proof
- `me_campaign_a_later_chapter_on_the_card_is_found`: a card with chapters 0 to 2 and a chapter 9 that nothing describes; then its table, a
  pack, the switch for loose files, and the table of another chapter. With the old rule in place of the new one the test fails
  at the two lines that expect the later chapters.
- Host, 75f36199 with this change: 1,194 `me_` cases, 0 failed, 717 skipped because they need the game data.
- Vita, 27 December 2026, 75f36199 with this change and its package of chapter 9: the chapter starts and plays (film g27-c9). The same package with
  75f36199 alone stopped before the first picture.

## Gain
Chapters 3 to 9 can start on the Vita.

## Limits and reuse
Any game whose chapters come as separate packages needs this: the list of what is on the card must not depend on what the program knows.
A pack that brings no table is refused only after it is mounted. The start reads one more small file for each later chapter.
