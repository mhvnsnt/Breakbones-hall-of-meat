---
title: The title has its song and the menus have their clicks, on one output that lives from the title to the game
kind: rule
scope: game
status: host-proven
commits: [5e599cff, df7ab3db, 2e59aa6d, cea6d642, ed86c342, 6a61ed1e]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/music_tracks.cpp, src/core/audio_runtime.cpp, src/core/audio_data.cpp, src/core/audio_data.h, src/core/streaming.cpp, src/core/me_title.cpp, src/core/me_menus.cpp, src/core/ui/base_scene.cpp, src/vita/audio_out.cpp, src/vita/me_audio_bridge.cpp, src/vita/me_main.cpp, tools/me_cook_audio.cpp, tools/kismet_bench/set_music.py, tools/kismet_bench/graphs.py]
games: [Mirror's Edge]
---
## Problem
The title and the main menu were silent. In a level the buttons of the menus were silent too.

## Cause
Each of these alone was enough:
- The title opened no sound output. Only the levels did.
- Its map asks for one of 21 small maps, `TdMainMenu_Audio0` to `20`, each with one song. The title had no level streaming.
- `SeqAct_SetInt` chose the song. It looked for a list or a default and wrote 0; this game has one number, `Value`.
- `SeqAct_SetMusicTrack` was not written.
- The interface gave its sounds to nobody, and `A_HUD`, which has them, was in no bank.

## Change
- `SeqAct_SetInt` and `SeqAct_SetFloat` put `Value` into `Target` (`0x00e18890`, `0x00e187d0`). `SeqAct_SetObject` takes its
  default for an empty variable too (`0x00e089d0`).
- `SeqAct_SetMusicTrack` (`0x00fbb730`, `0x00fb9fb0`) puts the linked track into the bank: the one of the same type gets the
  new cue and fades and keeps `bAutoPlay`; else it is added.
- A sound of a scene plays on the controller of the player (`0x00ef81a0`). A sound whose group has `bIsUISound` goes on while the
  game stands still (`0x00b6fc7f`, `0x00b70329`).
- The song of a track goes on when its map leaves (`0x00b85110` stops no sound). Its waves leave with it, once it is quiet.
- A second bank, `menus/audio`, stands beside the bank of a level. A payload says which of the two it is in.
- `me_main` has one output. A world that ends lets it rest: the port and the thread stay, the ring and all sounds go.

## Why it is safe
- A card without `A_HUD`, without the small maps or without the second bank keeps its silent menus.
- A level opens the output that the title had. There is no second ring or thread.
- The volumes are those of the options: the title gives them to the mixer by the same path as a level.

## Proof
- `set_music.py`: 3 x 4,000 random banks, 272,727 values, none differs from the PC. It stopped at the first case before.
- `graphs.py` with the two actions: 540 graphs, 1,086,321 values, none differs. SetInt ran 2,119 times in the last 300 of them.
- `me_set_int_and_float_fill_their_targets`: the number of the action, then that of a linked variable. Green on the merged tree of g20 (26510c15).
- `me_vita_glue_audio_a_change_of_zone_gives_no_volume_of_its_own`: 30 % before the change of the bank, after it, and in the next title.
- MEASURED on the host: title, chapter 1, its pause, title again. The clicks of the pause are heard, the song of the title starts once each time.
- `me_vita_glue_audio_keeps_one_port_for_all_worlds`, `me_audio_bank_of_the_menus_beside_a_level`.
- `me_menus_play title` with sound: `A_M_Menu` starts by itself, fades in for 2 s and plays through the menus; another song
  crosses over with it; the first one comes back.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Encoded waves held in the title (MEASURED) | 4.96 MB, 3.0 to 3.1 MB with two other songs | not measured |
| The same after three songs, before the waves left | 11.0 MB | not measured |
| On the card: bank 79.4 MB, small maps 19.5 MB (MEASURED) | +99 MB | not measured |

## Limits and reuse
- The pictures that can be unlocked, `TdMainMenu_Images`, are not on the card: the title leaves such a request alone.
- The new song loads its small map in one frame.
