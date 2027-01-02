# L1 checkpoint audio activation

The capture below predates [localized import resolution](COOKED_PS3_AUDIO.md).
The current checkpoint route also plays six DocUp lines at ticks 122,
140, 370, 388, 465 and 483. The older tables describe the original run.

`SeqAct_PlaySound` completion follows the game-side sample clock. An action
that owns a `Finished` output fires it when the last leaf ends, on the same
scenario tick with inline or threaded rendering. The `audio f… callback …
output=Finished` trace records the activation tick.


The fixed chapter-one checkpoint projection includes the one pending audio input
actually present in `Alice2Checkpoint.sav`: Music_01 `SeqAct_PlayMusicTrack_2`,
input 0, remaining delay **9.456671714782715 s**. The old projection restored the
player pose and streaming flags but discarded `Sequence.DelayedActivatedOps`.
Replaying the intro's remote events would start already completed story actions;
restoring the saved pending input avoids that.

## Evidence and scope

The measured run2 save has SHA256
`f4d773a009ae43953af28724d1d0d8220158b02b9a473600355028d6b3b7d6c6`.
Its five compressed Kismet arrays start at file offsets `0x1eab0`, `0x24980`,
`0x2a493`, `0x3009a`, `0x34b5c`. They use LZO, with 567306 unpadded decoded
bytes. `tools/checkpoint_kismet.py` reads all **962** serialized sequence objects
using the game's cooked reflection, reaches the exact archive end, and prints
the active and delayed operations. Music_01.Main_Sequence begins at decoded
`0x89232`; its pending entry names PlayMusicTrack_5 as the activator and
PlayMusicTrack_2 as the destination. A string occurrence alone is not evidence
of activation: the archive also contains all inactive actions.

Native evidence: checkpoint save `sub_82B45470`, checkpoint load wrapper
`sub_82A8CCD8` → `sub_82B480F0` → `sub_82B46798`, reference writer
`sub_82B43BF0`, archive reader `sub_82B43F98`, post-restore traversal
`sub_82B464B0`, and FName serialization `sub_8239C7E0`. The reference writer
excludes UInterpData bodies; their references remain in the saved graph.
The cooked `AliceGame.SeqAct_Checkpoint.Activated` calls SaveCheckpoint or
LoadCheckpoint, rather than synthesizing the intro completion remote event.

Cooked Music_01 RemoteEvent_3 (`audio_end_bumby_cinematic`) starts
PlayMusicTrack_5 (`Statement05_Cue`); its Out links to PlayMusicTrack_2
(`Mystery_AMB_1_LOOP_PnoCello_Cue`). The destination input has a **12 s**
authored delay. The save was taken with 9.456672 s still pending. The runtime
restores the remaining delay once, and resolves the destination only among
registered sequences, allowing its streaming level to arrive later. It does
not reapply the 12 s delay or replay the activator. This is the same measured
checkpoint projection as the existing pose/level record, not a general save
loader. Full actor/Kismet restoration remains outside that projection.

MusicTrack_2's cooked FadeInTime=5 and FadeInVolumeLevel=1 are honored.
`WorldInfo.UpdateMusicTrack` wrapper `sub_82585168` calls `sub_82783EB8`, which
passes those fields to AudioComponent.FadeIn (`sub_824A3A78`). Cue gain .75 ×
wave gain .75 = .5625; class and master remain unity. No master boost.

Activating music exposed a Vorbis resampling defect: looking ahead across a
4096-frame decoder buffer replaced the last frame while 44.1→48 kHz could
still need it on the next output sample. The next cache lookup failed and
ended the 81.725533 s stream after about .86 s. The cache now retains the last
frame across a refill; interpolation and both channels can still read it.
The actual cue remains playing through tick 899 in the data regression test.

## Loaded-level census

`amr_world --audio-activation-audit FILE` records loaded packages, every audio
actor/component, sequence op, output edge, sound-track key, Matinee binding,
event TriggerCount change and action ActivateCount change. It also emits the
reflection schema required by the checkpoint inspector. No activation is
performed by this diagnostic. `tools/audio_activation_report.py` produces a
CSV row for each audio object's nearest upstream event, the complete edge
chain, route/pad event and action ticks, and the blocking branch/event.

Both starts load the same 16 packages. Adoption ticks (zero-based observer):
P/Doctor_Ins 0, Minge_World 14, Cin_114 16, Doctor_Ext 18, DocUp 20,
DocLow 22, Doctor_Ins2 27, Doctor_S 29, Road 32, Minge_01 38, Market 43,
Minge_02 49, Pubs 55, Sound_01 57, Music_01 59. All **24** placed
SeqEvent_LevelLoaded events fire at adoption in both modes; the two initial
persistent events also receive Beginning of Level at startup. Streamed events
receive Loaded and Visible only. There are no placed deprecated
SeqEvent_LevelBeginning or SeqEvent_LevelStartup objects.

The census contains 116 exact PlaySound actions, 13 Speak subclasses, 8 music
actions, 65 AmbientSound actors, and 22 InterpTrackSound tracks. The tracks
contain dialogue, foley and discrete SFX, not an extra ambience/music bed;
their key playback remains the existing Matinee audio limitation. Two tracks
are empty. There are no placed AmbientSoundSimple/NonLoop variants or
InterpTrackAudioMaster tracks. Eight placed AudioComponents are inspected too.

| Audio entry | Authored event/path | Checkpoint route / centred live pad |
|---|---|---|
| Market violin PlaySound_0 | LevelLoaded_2 → looping Interp_9 initial Sound_Violinist key; Touch_5 also links it | Both start voice at audio tick 45; listener outside radius 1500 |
| Sound_01 six ambient loops | bAutoPlay actors/components at level adoption, independent of Kismet | Both start at tick 57; route outside every radius, pad tractor just inside |
| Sound_01 fireplace | Same autoplay; cue FirstNode=None | Request at 57, no voice |
| Other 58 ambient actors | Component cue=None | No audio request to make; no missed native autoplay path |
| General no-target PlaySound_65 | audio_door_open OR audio_cin_alley | Neither event fires in either replay |
| Sound_01 Bumby PlaySound_64 | audio_end_bumby_cinematic → Gate_25 | Intro event already consumed before save; not re-fired on resume |
| Music_01 Track_5 → Track_2 | audio_end_bumby_cinematic, then delayed input | Event not replayed; saved Track_2 impulse restored; audio starts 284 in both |
| Music_01 Track_6 | audio_door_open | Minge_01 Touch_1 sends event; not touched in either replay |
| Music_01 Track_0 | Tp_rooftops | No sender event in either replay |
| Music_01 Track_1 (stop) | end_ambient_sound_details | No event in either replay |
| Music_01 Track_7 | Touch_3 | Not touched in either replay |
| Cin_114 music start/stop | PlayCin111/Console_3 → gates/movie/Matinee music_start/music_fade | No intro replay from checkpoint; both inactive |
| DocUp PlaySound_3 / _8, Speak_1 / _5 | Touch_4 at 121,369 / Touch_6 at 464 | Route activates; pad never touches; localized wave children absent in loaded cue graph |
| DocUp PlaySound_7 | Same Touch_4 → Switch_1 Link 1 | Switch selects Link 2, to PlaySound_3, both route visits |

The persistent chapterpoint chain sends PlayCin111 only after
SeqEvent_ChapterPointLoaded_1, fades/teleport, land/visibility/streaming and
checkpoint actions. That is a chapter intro path, not a resume event.
Cin_114's completed Matinee sends audio_end_bumby_cinematic. The saved remote
event TriggerCounts prove it ran before this checkpoint. General's door event
belongs to a later Minge_01 touch; its two distant autoplay actors are distinct
from the listener-relative Kismet cue. No actor is moved or cue forced global.
See the generated CSV/JSON for every other voice/action, event and chain.

## Reproduction

Private data evidence is under `amr-data/bh-activation-proof`. Commands from a
host build worktree (substitute absolute paths as needed):

```sh
build/host-bh/amr_world "$DATA/packages" --ticks 900 --start checkpoint \
  --route chapter1_progress --audio-levels --kismet-trace \
  --audio-activation-audit "$PROOF/route-after.tsv" --audio-wav "$PROOF/route-after.wav"
# Replace --route with --pad-script "$PROOF/centred.pad" for stationary live input.
python3 tools/checkpoint_kismet.py --schema "$PROOF/route-after.tsv" \
  --save "$SAVE" --lzo-library /opt/homebrew/opt/lzo/lib/liblzo2.dylib \
  --out "$PROOF/saved-kismet-state.json"
python3 tools/audio_activation_report.py --route "$PROOF/route-after.tsv" \
  --pad "$PROOF/pad-after.tsv" --route-log "$PROOF/route-after.log" \
  --route-wav "$PROOF/route-after.wav" --pad-log "$PROOF/pad-after.log" \
  --pad-wav "$PROOF/pad-after.wav" --out "$PROOF"
```

`centred.pad` contains 900 frames of `0.0333333333 128 128 128 128 0`.
The music request is restored on Kismet frame 284 (observer frame 283); the
first rendered audio block is tick **284**, approximately **9.467 s**. All
reported voice levels include the leading silence and authored fade over the
full 30 s WAV; voice levels are before s16 quantization, total levels from WAV.
