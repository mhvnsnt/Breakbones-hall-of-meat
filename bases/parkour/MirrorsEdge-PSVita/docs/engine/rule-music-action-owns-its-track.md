---
title: Each music action has its own track
kind: rule
scope: game
status: host-proven
commits: [132c5180]
files: [src/core/music_tracks.cpp, src/core/audio_runtime.h, src/core/audio_runtime.cpp, src/core/kismet.cpp, src/core/dead_actors.cpp]
games: [Mirror's Edge]
---
## Problem
In the lift with the policemen of chapter 1 the stinger stopped as soon as it began. At the way out at the bottom the chase music
of the next level stopped after a tenth of a second, and nothing played until the next event.

## Cause
`SeqAct_CrossFadeMusicTracks` faded, changed and stopped every sound of the class Music. That took the music of the other levels
and the stingers of `SeqAct_PlaySound` too. On the PC the action holds the component that it started (`CurrPlayingTrack`) and
acts on that one only.

## Change
`music_tracks.cpp` holds a record for each action.
- Play (00fbb200): the track of the bank goes to `NextTrackToPlay`. Nothing happens when the action plays this track already.
  The delay counts only when the action has a track.
- The next tick (00fba0d0, 00fba8c0) starts the new track. The old one goes with the fade out times of the new one.
- Fade out (00fbb0d0): the values of the track in the bank whose type is `CurrTrackType`.
- Level: both values are 0 without a linked variable.
- The volume is the product of three factors, as in 00b6f570: the fade in, the fade out (00b65b30) and the level (00b65c20). A
  fade out begins at full volume again when another one was on its way. A change of level begins where the last finished one
  ended. A change to the level that the track has already gives full volume while it lasts.
- A track that has ended counts as playing until the next collection. After that an order to the action starts it again.
- When the level leaves, the track of the last action that got one plays on until another action gets one (00b85110 stops no
  sound, and `WorldInfo.LastMusicAction` still refers to the action). A death reloads only the script and art levels, so the
  music goes on.

## Why it is safe
Only actions of this class use the record. Other sounds, menus and films keep their own way. The other game keeps its old path.

## Proof
`tools/kismet_bench/music.py`: random orders to the actions of two maps, with random fades. The PC's own functions and ours get
the same ones. Seeds 1 to 6: 18,000 ticks, 814 tracks, 1,325,555 values (start, volume in each tick, end, type, time), none
differs. With the
code before, seed 1 has 15,330 values that differ, and 905 times a sound that no action plays had lost its volume.
`me_music_of_one_level_leaves_that_of_another_alone` runs the two places with the real sequences and the real lengths of the
sounds. What plays:

| Second | Before | Now |
|---|---|---|
| 1 | nothing | stinger_02 |
| 2 to 6 | chase_013 | stinger_02, chase_013 |
| 7 to 9 | chase_013 | chase_013 |
| 10 to 17 | nothing | chase_01 |

The lift gets its event at 1 s. The next level starts its chase at 10 s, and the fade of the lift comes at 10.1 s and 14.1 s.

## Gain
29 maps have one such action each: 4 in chapter 1, 3 each in chapters 2, 3, 5, 7, 8 and 9, 5 in chapter 4 and 2 in chapter 6. The training
level has none.

## Limits and reuse
- Read, not run: what happens when a level leaves, and that the collection forgets a finished track.
- The PC also collects at regular times. We collect when levels have left, so a finished track counts as playing for longer.
- The bench answers itself for the search of linked variables, the creation of a component and the three script functions.
- A track at volume 0 gets the smallest number there is, because our mixer ends a voice that goes to 0.
- Cost: one record for each track that plays, and one command to the mixer in a tick in which its volume changes. Not measured
  on the console, and not played yet.
