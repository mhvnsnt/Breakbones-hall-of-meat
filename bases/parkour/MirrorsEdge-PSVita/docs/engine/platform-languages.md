---
title: Ten languages, each from the texts, the voices and the letters of the PC game
kind: platform
scope: engine
status: host-proven
commits: [d53de6fb, 9c9c4c37, c5172b11, f377977d, 4b644efa, 037c47cc, cc482a5a62, 5d5ce717fb, a931b1ff07, b2edb58146]
files: [src/core/ui/data_online.cpp, src/core/ui/data_resources.cpp, src/core/me_save.h, src/core/me_menus.h, src/core/ui/widget_objects.cpp, src/core/me_language.h, src/core/me_language.cpp, src/core/me_texts.h, src/core/me_texts.cpp, src/core/ui/picture_pack.cpp, src/core/audio_runtime.cpp, tools/me_languages.py, tools/me_cook_captions.cpp, tools/me_cook_menus.cpp, tools/me_cook_audio.cpp, src/core/me_hud.cpp, src/core/me_hud.h, tests/unit/test_me_hud.cpp, src/core/me_save.cpp, src/core/me_menus.cpp, src/vita/me_main.cpp, src/vita/me_ui_gxm.cpp, tests/unit/test_me_save_hud.cpp]
games: [Mirror's Edge]
---
## Problem
The PC game has ten languages in our reach. The port had two, chosen in ten places of the code by one byte of the save.

## Cause
- `profile.sav` refuses any byte but French or English, so a new value would make the save invalid for an older build.
- A string of a package is read as Latin-1: a caption of Polish or Russian came out as question marks.
- The fonts of Polish, Russian, Czech and Hungarian are a package `UI_Fonts_Final_<CODE>` that the PC loads in the place of the western one.
- `TdGame` holds its own copy of six western fonts. A font named by its path gave that copy, so those texts lacked letters.

## Change
1. `me_languages.py choose`: what the player asks for, else `Language=` of the PC game, else English.
2. `languages.txt` on the card lists the languages, the first one first. The start takes the name that the player chose in our own options, else the language of the console, else the first of the list. The Vita overlay supplies a separate language row.
3. The chosen name is one more text setting of `settings.sav`, with a number that the game does not use. `profile.sav` keeps its byte: 0 for French, 1 for all others.
4. `me_cook_captions` writes `audio.vst` from the texts of the game, as the PC fills `Subtitles` of a SoundNodeWave. The voices and the captions may come from two folders: Czech, Hungarian and Portuguese speak English.
5. `menus.meup` holds the letters of a language under `<CODE>:<path>`. The scripts read `menus/<CODE>/UI_Fonts_Final.upk`.
6. `me_texts.cpp` has every text that is ours, in ten languages. Its last column names the languages that a native reader has to check.
7. A font is the one of the package that its path names (`font_of_package`). Its place is kept, so it is looked for once per font.
8. Before a chapter starts, `me_missing_voices` looks for its voices. Without any, a page names the missing folder and goes back to the main menu; the program closed before.

### Title and pause controls

Normal startup opens the retail title when the installed root `menus.meup` can be read.
Place `old_menus.flag` in the data root to use the built-in menus. It takes precedence over
`real_menus.flag`, which opts a direct boot into the retail menus. Remove the old flag to revert.
The built-in title also handles a missing pack or a save read error.

SELECT opens Vita Settings on the main menu and both retail pauses. The panel captures
buttons until release. Graphics offers 30 FPS or 60 FPS (unlocked), with no guaranteed frame rate.
The language row is editable at the title, where closing the panel rebuilds the menu.
During a pause the grey row explains the restriction. Update checks remain editable.
During play SELECT still opens objectives. Films hide the badge.

All installed chapters appear for every player. On the first visit, the
`InstalledChaptersOnly` policy enables `LoadLevelButton` in the live main
menu and offers the installed `TdMaps` rows. The retail progress mask
remains the source for bonus artwork, music and videos. Changing
`kMeChapterPolicy` to `Retail` restores progressive selection.
A failed interactive chapter load returns to the title. Automated runs retain the error.

The title reads profile and settings independently. One bad generation moves
to its single `.damaged` slot when its twin is good. A failed rename leaves
that family read-only. With no valid generation the localized fallback offers
retry, offline play and an explicit reset. A later read error or timeout
does not disable future checkpoints. The options journal checks all four
files before replay and moves aside if a valid file has advanced. After
two failed reads at startup it moves to `profile.sav.undo.damaged`. If a
panel edit and its rollback both fail, the next save retries recovery
before writing. Offline play leaves the journal in place.
See [save recovery](../ME_SAVE_UX.md#atomic-write-and-recovery-contract).
Release requires the stream cap from #5A and a console run through SP00, SP01 and pause.

### SELECT in the story
The chapter page used to fall through to the training challenges after Flight. For every numbered chapter,
`MeHud::load_catalog` now reads the map provider's `MapName` and both objective providers' `FriendlyName`
from the selected TdGame localization. The files spell the keys both `OBJ_nA/B` and `OBJnA/B`.
Lookup by key keeps A before B even when a translation orders its sections differently. The page uses
the full text width because the training picture belongs only to training. A missing map title leaves
the chapter ID. A missing objective leaves no row. The page summarizes both objectives for the chapter,
without inferring progress from a checkpoint.

## Why it is safe
A language that is not on the card, a list that says nothing, a card from before the list and an unknown console all give a language that is there. Each step has a test in `test_me_language.cpp`.

An older build passes over the name in `settings.sav`, and drops it when it saves: the console decides again.

## Proof
With the retail title packages, `me_vita_ux_retail_first_visit` checks the
chapter button, map rows and three bonus lists with an empty save directory.
`me_vita_ux_retail_settings_read_error` starts a new game with and without
a read fault and compares the settings bytes.

The host test `me_hud_select_reads_the_chapter_and_both_objectives_from_the_card` compares 54 fields
across nine chapters in FRA and INT. It also checks the selected row and the return to play. A separate
test switches an open page between training, a chapter with no localization and the second prologue area.

Letters in video memory, KB per page of the menus (MEASURED on the PC with the page loader of the console and its pack):

| Page | FRA | INT | DEU | ESN | ITA | POL | RUS | CZE | HUN | POR |
|---|---|---|---|---|---|---|---|---|---|---|
| Main menu | 256 | 192 | 192 | 256 | 256 | 448 | 240 | 208 | 384 | 352 |
| Pause | 256 | 256 | 288 | 288 | 256 | 448 | 384 | 400 | 448 | 288 |
| Options | 192 | 192 | 256 | 288 | 192 | 336 | 384 | 320 | 464 | 352 |
| Game settings | 320 | 320 | 320 | 384 | 320 | 448 | 464 | 576 | 512 | 448 |
| Gamepad | 384 | 384 | 384 | 384 | 384 | 544 | 464 | 544 | 544 | 448 |
| Video | 320 | 320 | 320 | 384 | 320 | 448 | 336 | 448 | 512 | 448 |
| Sound | 320 | 320 | 320 | 320 | 320 | 576 | 400 | 384 | 448 | 448 |

The worst is HUN, Options: 272 KB over French. The memory that the loader holds grows by 256 KB at most. The order was 0.3 MB.

No page takes a letter of another package, and pictures of the Polish, Russian, Czech, Hungarian and German pages were looked at: each letter is there.

- Captions (MEASURED): those made from the texts equal those of the packages in English, 68, 274 and 443 tracks of three banks. In French 4 lines differ in each bank, two cries and two impacts (`A_VO_AI_Success_11` to `14`): the package kept the English description, the text has the French one, and the text wins. The game marks all four as never shown.
- Voices (MEASURED): one line of SP00, cooked and decoded for each of the seven languages with voices. No silence, seven different sounds, 8.2 to 9.3 seconds, 100 to 114 KB.
- Letters: each character of every caption of the ten languages has a picture in our own letters.
- Unit tests of the choice at the start, of the name in `settings.sav` in both ways, and of the texts. `tests/test_me_languages.py` for the converter.
- The start (MEASURED on the PC, `tools/me_language_check.py`, 32 of 32): the same function as the console (`me_language_start`), up to the main menu, with its fonts, its voices and its captions. Values -1 to 19 and 99 of the system setting; a language without its voices speaks English and shows English captions; one without its texts or its letters is not taken; an empty list is English; Czech and Hungarian start when they are first in the list.
- The program for the console compiles and links with all of it. eboot.bin 5,297,851 bytes, beside 4,627,278 of release 90bd84ac: the difference is all the work since, not the languages alone.
- The page of the missing voices (MEASURED on the PC, unit test): each of the ten languages, inside the screen, and the keys that leave it. How the console goes to it and back is READ.
- Not done: nothing was run on the console.

## Gain
Ten languages in the place of two. No speed is gained or lost by design; not measured on the console. The size of all the sounds of a language on the card is not measured: one line of each was cooked.

## Limits and reuse
The console has no Czech and no Hungarian in its settings: these two start when they are first in the list, or alone. Japanese, Korean and Chinese are open: 900 to 1500 letters each need a measure of memory. The menus of ours, which the real ones replace, stay French or English.
