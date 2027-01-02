# Audio (the first level)

The first level is `Chapter1_L1_P`, its 27 streamed sublevels and the 11
`_LOC_INT` dialogue packages (`docs/STREAMING.md`). The Xbox 360 cook stores
every wave as XMA2. `src/core/audio_data.{h,cpp}` reads the cooked
headers and builds the cue graph, `src/host/amr_audio.cpp` decodes every wave
with FFmpeg and writes the Vita set to `../amr-data/vita-audio/`. Nothing in
this file is a guess at the source data: every number below is measured by
`amr_audio --list`, `amr_audio --decode` or `amr_audio --convert`.

## Inventory

Packages inspected: `Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame`
plus every `Chapter1_L1_*.upk` unpacked by `tools/amr_unpack.py`. That is 39
level packages (28 level/sublevel packages + 11 `_LOC_INT` dialogue packages)
and 46 linked packages in total. The 12 sublevels that had no package in
`../amr-data/packages` and the 11 `_LOC_INT` packages were unpacked from
`../mac-run/game/AliceGame/CookedXenon` for this measurement.

| Item | Measured |
|---|---:|
| `SoundNodeWave` objects | 976 |
| Waves with XMA2 payload | 976 (100%) |
| Decoded without error | 976 (100%) |
| `SoundCue` objects | 355 |
| Cue graph nodes (all classes) | 1,486 |
| Cue graph edges to a missing object | 0 |
| Cues with an empty graph (`FirstNode=None`) | 1 |
| Largest cue graph | 29 nodes |
| `AmbientSound` actors | 66 |
| Ambient actors with a per-actor cue | 7 |
| Kismet audio actions | 142 |
| XMA2 payload on disk | 17,743,872 B |
| Tagged `RawPCMDataSize` | 156,828,282 B |
| Decoded PCM | 49,116,928 frames / 156,796,928 B |
| Total duration | 1,491.73 s |
| Sample-rate / channel layouts | 22,050 Hz mono 777; 22,050 Hz stereo 25; 22,050 Hz 4-channel 5; 44,100 Hz mono 130; 44,100 Hz stereo 37; 44,100 Hz 4-channel 2 |

Waves per package (base package -> wave count; `_LOC_INT` rows are dialogue):

| Package | Waves | Package | Waves |
|---|---:|---|---:|
| Chapter1_L1_P | 0 | Chapter1_L1_Minge_03 | 61 |
| Chapter1_L1_Doctor_Ins | 18 | Chapter1_L1_Minge_04 | 56 |
| Chapter1_L1_Doctor_Ins2 | 18 | Chapter1_L1_Minge_04_S | 0 |
| Chapter1_L1_Doctor_Ext | 31 | Chapter1_L1_Minge_05 | 56 |
| Chapter1_L1_Doctor_Office | 13 | Chapter1_L1_Roof_01 | 74 |
| Chapter1_L1_Doctor_S | 0 | Chapter1_L1_Roof_01_S | 0 |
| Chapter1_L1_Cin_114 | 20 | Chapter1_L1_Roof_02 | 25 |
| Chapter1_L1_Cin_115 | 33 | Chapter1_L1_Minge_World | 26 |
| Chapter1_L1_Cin_117 | 80 | Chapter1_L1_Sound_01 | 76 |
| Chapter1_L1_LSP_Alley | 4 | Chapter1_L1_Music_01 | 5 |
| Chapter1_L1_LSP_DocLow | 0 | 11 `_LOC_INT` packages | 110 |
| Chapter1_L1_LSP_DocUp | 0 | | |
| Chapter1_L1_LSP_Market | 47 | | |
| Chapter1_L1_LSP_Pubs | 15 | | |
| Chapter1_L1_LSP_Road | 22 | | |
| Chapter1_L1_Alley_01 | 56 | | |
| Chapter1_L1_Minge_01 | 74 | | |
| Chapter1_L1_Minge_02 | 56 | | |

`SoundNodeWave` carries `Duration`, `NumChannels`, `SampleRate`,
`RawPCMDataSize`, `bLoopingSound`, `Volume`, `Pitch`, `CompressionQuality`,
`SpokenText`, `Subtitles`/`LocalizedSubtitles` and the five cooked bulk fields
`RawData`, `RawPCMData`, `CompressedPCData`, `CompressedXbox360Data`,
`CompressedPS3Data`. The Xbox 360 data is in `CompressedXbox360Data`; the
tagged bulk structs are zero because the data is baked into the native tail.
The 110 dialogue waves carry subtitle records while `SpokenText` is empty in
this cook; 108 cues use the `ActVO`/`CinematicDialog*` sound classes.

### The cooked wave tail

Every wave body is `[state frame][NetIndex][tagged property list][native
tail]`. The native tail is, in the first-level cook:

```
+0    48 B   cooked FUntypedBulkData record (zeroes and the bulk offsets)
+48   12 B   FXmaInfoHeader from the XBox 360 cooker: WaveFormatLength 52,
             SeekTableSize 0, CompressedDataSize
+60   52 B   XMA2WAVEFORMATEX, big-endian
+112  N  B   XMA2 bitstream
+N+112 16 B  trailer (not consumed)
```

`FXmaInfoHeader` and `XMA2WAVEFORMATEX` are the structures UE Viewer's
`SaveXMASound` writes for the same cook. The format tag is `0x0166`, channels
are 1, 2 or 4, and `BytesPerBlock` is 2048. `PlayLength` matches the decoded
sample count rounded to the XMA block boundary. The `nSamplesPerSec` field in
the 52-byte block differs from the tagged `SampleRate` by up to 13 Hz (for
example 22,063 against 22,050); the tagged value is what the cooker's
`WAVEFORMATEX` was built from and is the one the converter uses. The 16 bytes
after the compressed data are skipped. The tool treats any other format
length, a non-XMA2 tag, or a payload that runs past the tail as a failure with
a reason; none occurred.

## Cue graph

`SoundCue.FirstNode` names the graph root; `SoundNode.ChildNodes` names the
children. Every object is a `SoundNode` subclass and the wave leaves are
`SoundNodeWave` objects (a cue can contain the same wave object in several
branches; 976 waves produce 991 wave nodes).

Node classes in the first level:

| Class | Nodes | Semantics found in the data |
|---|---:|---|
| `SoundNodeWave` | 991 | Leaf: plays the XMA2 wave. `Volume`, `Pitch`, `bLoopingSound`, `Duration`, sample rate and channels are the wave's tagged values. |
| `SoundNodeAttenuation` | 238 | `bAttenuate`, `bSpatialize`, `dBAttenuationAtMax`, `DistanceAlgorithm`, `DistanceModel`, `RadiusMin`, `RadiusMax`, `ReverseMinVolume`, `LPFRadiusMin`, `LPFRadiusMax`; the `MinRadius`/`MaxRadius`/`LPF*Radius` raw distributions are empty in this cook, so the scalar radius fields are the payload. `bSpatialize=false` on the 2D loops. |
| `SoundNodeRandom` | 127 | `Weights` (one per child), `bRandomizeWithoutReplacement`, `HasBeenUsed`, `NumRandomUsed`; picks one child. |
| `SoundNodeModulator` | 118 | `PitchMin`/`PitchMax`, `VolumeMin`/`VolumeMax`; the continuous modulation distributions are empty at this level. |
| `SoundNodeLooping` | 11 | `bLoopIndefinitely`, `LoopCountMin`/`LoopCountMax`, `LoopCount` distribution; the ambient loops use `bLoopIndefinitely=true` with the cooked 1,000,000 sentinel. |
| `SoundNodeMixer` | 1 | `InputVolume` array; mixes all children. |
| `SoundNodeConcatenator` | 0 | Class exists in `Engine`, not used by this level. |
| `SoundNodeDelay` | 0 | Class exists in `Engine`, not used by this level. |
| `SoundNodeWaveParam` | 0 | Class exists in `Engine`, not used by this level. |
| `SoundNodeDistanceCrossFade` | 0 | Class exists in `Engine`, not used by this level. |
| `SoundNodeAmbient` / `AmbientNonLoop` | 0 | Class exists in `Engine`, not used by this level; the level's ambience is `SoundNodeAttenuation` + `SoundNodeLooping` + `SoundNodeWave`. |

Cue-level fields: `SoundClass`, `SoundGroup`, `VolumeMultiplier`,
`PitchMultiplier`, `Duration`, `MaxConcurrentPlayCount`,
`MaxAudibleDistance`, `bOverrideAttenuation`, the FaceFX group/anim names and
`FirstNode`. The tree the tool writes to `audio-cues.txt` is the runtime's
input model.

One cue has no graph: `Chapter1_L1_Sound_01.SFX_London_Common.
london_small_fireplace_wider_Cue` (`SoundClass=Ambient`, `FirstNode=None`). It
is placed on `AmbientSound_2` but produces no sound; the fireplace may be
driven by an actor that is not in the cooked packages.

### SoundClass names

Cue `SoundClass` values and cue counts:

| Name | Cues | Name | Cues |
|---|---:|---|---:|
| `ActVO` | 78 | `FoleySteps` | 84 |
| `Ambient` | 45 | `GameMusic` | 10 |
| `Ambient_ND` | 6 | `Stinger` | 4 |
| `CinematicDialog` | 3 | `Weapon` | 13 |
| `CinematicDialog_Dry` | 27 | `npc` | 14 |
| `CinematicFX` | 71 | | |

No `SoundClass` asset is exported by the level or `AliceGame`; the CDO of
`Engine.SoundClass` is the only object of that class. `SeqAct_SetSoundMode`
points at `SoundClassesAndModes.Default`, whose package is not in the cooked
set (the object is an unresolved import). The runtime therefore has to carry a
small name -> volume table and start every class at 1.0; the engine's
`SoundClassesAndModes` asset cannot be read from these packages.

### What the first 900 frames request

`amr_world --ticks 900` and `--route chapter1_first_event` were run with
`--kismet-trace`; the trace files are the source of these counts.

| Request | 900 frames | Route |
|---|---:|---:|
| `Engine.Actor.PlaySound` native calls | 0 | 0 |
| `Engine.AudioComponent.Play` native calls | 0 | 0 |
| Kismet `SeqAct_PlaySound` activations, current HEAD | 0 | 0 |
| Kismet `SeqAct_PlaySound` activations, 06:39 host-n log | 1 | 1 |
| Kismet `SeqAct_PlayMusicTrack` activations | 0 | 0 |
| Kismet `SeqAct_Speak` activations | 0 | 0 |
| Kismet `SeqAct_SetSoundMode` activations | 1 | 1 |
| Ambient actors auto-playing a cue | 7 (game behaviour) | 7 |

The one PlaySound request in the 06:39 `build/host-n` log is
`Chapter1_L1_Sound_01 ... Main_Sequence.SeqAct_PlaySound_0` at frame 3. Its
`PlaySound` is `SFX_London_L1.sfx_london_l1_architects01_Cue`,
`VolumeMultiplier=0.8`, `PitchMultiplier=1`; the cue is an
`Ambient`/`Random(2)` of `sfx_london_l1_architects01` and
`sfx_london_l1_architects02`. The `SeqAct_SetSoundMode` at frame 2 targets
`SoundClassesAndModes.Default`.

The current HEAD build (09:50) reports 0 PlaySound activations because its
Matinee run prints 35 interps with **0 event activations**, where the 06:39
build fired `SeqAct_Interp_9`'s `Sound_Violinist` event at frame 3. The event
and the `SeqAct_PlaySound_0` link are still in the level's InterpData; the
regression is in the Matinee event-track handling committed after 06:39 and
is outside this brief's files. The audio model already has the cue; whichever
Matinee build wins must keep firing it.

The zero native counts are real, not a sampling accident: neither
`Engine.Actor.PlaySound` nor `Engine.AudioComponent.Play` is registered in
`src/core/natives_engine.cpp`, and no script in the 900-tick run reaches them
(the one Kismet request in the older build also stops at "not simulated").
The Kismet action is activated and logged as "not simulated", then completes
at once; the ambient actors' `PostBeginPlay` path never creates an
`AudioComponent`. A future audio runtime has to turn these three data-side
sources into voices:

1. the 1 activated `SeqAct_PlaySound`;
2. the 7 `AmbientSound` actors with an `AudioComponent` subobject and a
   non-`None` `SoundCue` (`AmbientSound_2`, `_3`, `_5`, `_12`, `_18`, `_19`,
   `_29` in `Chapter1_L1_Sound_01`; the six audible ones are the rooftop,
   factory01, factory03, tractor01, general01 and alley01 loops);
3. on levels outside the 900-frame window, the other 142 Kismet actions
   (119 `SeqAct_PlaySound`, including 14 `SeqAct_Speak`; 8
   `SeqAct_PlayMusicTrack`; 1 `SeqAct_SetSoundMode`).

Two of the eight music actions have `TheSoundCue=None`: they are the
fade/stop entries for the current track (1 s fade in, 1 s fade out,
`bAutoPlay=false`). The other six name `Bumby_Opening`, `Pris_Rooftop`,
`Mystery_AMB_1_LOOP_PnoCello`, `Statement05`,
`Main_Theme_B_Piano_Cello_END` and `Mystery_AMB_4_INTRO` in
`Chapter1_L1_Music_01`/`Cin_114`.

## Decoding (host only)

Decoder: FFmpeg 9.0.2, `xma2` decoder, LGPL-2.1-or-later build (`ffmpeg
-version` printed by `amr_audio`). It is an installed command-line tool; the
repository contains no FFmpeg or other GPL/LGPL source. The tool builds a
minimal RIFF/WAVE around each cooked `XMA2WAVEFORMATEX` and bitstream, runs
`ffmpeg -f s16le`, and reads the PCM back.

Measured on all 976 waves:

| Check | Result |
|---|---|
| decode failures | 0 |
| frames decoded | 49,116,928 (1,491.73 s) |
| duration against tagged `Duration` | 0 mismatches (tolerance 2,048 frames, two XMA blocks) |
| mean RMS / min / max | 1,451.0 / 115.1 / 13,891.5 |
| silent waves (RMS < 0.5) | 0 |
| full-scale samples | 1,666 of 49,116,928 (0.0034%), in 51 waves |
| clipping introduced by the converter | 0 (IMA clamps to int16; Vorbis music decodes to peak 30,310 with no full-scale samples) |

The 1,666 full-scale samples are in the source. They are concentrated in
loud Cin_115/Cin_117 effects and a few VO lines; a 976-wave batch that never
needs to run on the console. The host cannot listen, so the objective checks
are the duration match, non-zero RMS, the peak distribution and the per-wave
round trip of the chosen Vita encoder (the converter re-decodes every IMA file
and every Vorbis file it writes).

## Vita formats and budget

The Vita has hardware decoders for ATRAC9 (`SceAudiodec` type `AT9` /
`SceAtrac`), MP3 and AAC; the VitaSDK exposes only the decoder stubs and no
encoder. Sony's `at9tool` is not installed and is not part of the public SDK,
so ATRAC9 cannot be produced from this host. MP3 is possible but adds encoder
delay and padding, which the short SFX and the looped ambience do not want.
Vorbis has CPU decoders (`libvorbisidec`/Tremor and `libvorbis` are in the
VitaSDK; the runtime vendors public-domain `stb_vorbis`); IMA ADPCM has no
hardware decoder but costs a few operations per sample.

All sizes below are encoded file bytes measured by `amr_audio --convert` on
the 976 waves; PCM is the decoded s16 size.

| Category | Waves | PCM | IMA ADPCM | Vorbis (q4) | Recommended | Chosen size |
|---|---:|---:|---:|---:|---|---:|
| short SFX | 740 | 47,518,464 B | 12,159,680 B | 7,726,406 B | IMA | 12,159,680 B |
| ambience loops | 118 | 34,221,056 B | 8,702,980 B | 3,583,644 B | IMA | 8,702,980 B |
| dialogue | 108 | 24,883,968 B | 6,330,220 B | 4,329,553 B | IMA | 6,330,220 B |
| music | 10 | 50,173,440 B | 12,741,560 B | 3,643,597 B | Vorbis | 3,643,597 B |
| **total** | **976** | **156,796,928 B** | **39,934,440 B** | **19,283,200 B** | hybrid | **30,836,477 B** |

Reasons:

- **Short SFX: IMA ADPCM, 4:1.** A footstep is 0.1-0.5 s; codec delay and a
  Vorbis setup per voice cost more CPU than the bytes save. 12.16 MB for all
  740 one-shots fits the budget.
- **Ambience loops: IMA ADPCM, 4:1.** The six audible loops are 1-14 s and
  play continuously; IMA's fixed 512-sample blocks make the loop seam
  predictable and the decoder is cheap. Vorbis would save 5.1 MB but the
  runtime would run a decoder for every simultaneous zone.
- **Dialogue: IMA ADPCM, 4:1.** 108 lines, 411 s; lines are sequential, so
  the 2.0 MB saved by Vorbis is not worth an extra decoder on the voice path.
- **Music: Vorbis q4.** The ten music cues are 284 s of stereo 44.1 kHz beds;
  Vorbis is 3.64 MB against 12.74 MB for IMA and 50.17 MB for PCM. A single
  Vorbis decoder is a good trade for the largest single saving. The encoder is
  FFmpeg's built-in Vorbis encoder (stereo only; the ten music waves are
  already stereo). The runtime decodes it with the vendored `stb_vorbis`.
- **ATRAC9: not usable.** The Vita decoder is hardware, but no encoder is
  available; the same is true of the rest of the official Sony codec set.

The chosen container is 19.7% of the PCM size, 30,836,477 B (~29.4 MiB), in
`../amr-data/vita-audio/`:

```
audio-manifest.txt   one tab-separated line per wave:
                     package, object, codec, rate, channels, frames, bytes,
                     file, category, loop_begin, loop_length, volume, pitch
audio-cues.txt       355 cue trees with node class and node parameters
audio-requests.txt   the placeable ambience and every Kismet audio action
files/wNNNN.ima      IMA ADPCM: channel-major blocks of 512 sample frames;
                     4-byte header (int16 predictor, step index, 0) + 256
                     nibble bytes, 260 B per channel block
files/wNNNN.ogg      Vorbis, 44.1 kHz stereo
```

The manifest is written by `src/core/audio_data.cpp`; the files are not in
git (game data stays under `../amr-data/`).

## The mixer design

The manifest is enough for a first mixer with no engine changes:

- **Output.** `sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, 1024, 48000,
  SCE_AUDIO_OUT_MODE_STEREO)` with two buffers; mix in int16 stereo at 48 kHz
  in a worker thread. Linear-resample 22.05/44.1 kHz sources into the 48 kHz
  ring; at most one resample state per active voice.
- **Voices.** 32 hardware-independent voices is enough for this level (the
  seven ambience cues plus a few one-shots). A voice is one wave instance
  with: cue pointer, current node path, sample cursor, loop points, volume,
  pitch/rate, 2D or 3D flag, start/stop state. Priorities come from
  `SoundCue.MaxConcurrentPlayCount` (16 on this level) and the caller's
  ordering; steal the quietest/farthest when full.
- **Cue evaluation.** Walk `FirstNode` once per play to a leaf:
  `SoundNodeRandom` picks a child by `Weights` (without replacement uses
  `HasBeenUsed`/`NumRandomUsed` per cue instance), `SoundNodeModulator` draws
  a pitch/volume in `[min,max]` per play, `SoundNodeMixer` starts all
  children, `SoundNodeConcatenator` starts them in order, `SoundNodeLooping`
  repeats the child, `SoundNodeDelay` waits `DelayMin..DelayMax` and
  `SoundNodeAttenuation` supplies the distance/LPF/2D flags. The wave leaf
  uses `SoundNodeWave.Volume`/`Pitch`, then the cue's `VolumeMultiplier`/
  `PitchMultiplier`, then the `PlaySound` action's `VolumeMultiplier`/
  `PitchMultiplier`.
- **3D attenuation.** Listener = `PlayerCamera.CameraCache.POV.Location`;
  source = actor `Location` + the optional `SoundLocation`. With
  `bSpatialize=false` play 2D. Otherwise use `DistanceModel` (`0` linear in
  the first level), `RadiusMin`/`RadiusMax`, then `dBAttenuationAtMax`
  (-60 dB), and the LPF radii for a one-pole low-pass on the far side. The
  material curves (`MinRadius`/`MaxRadius` distributions) are empty here, so
  the scalar fields are the whole attenuation.
- **SoundClass volumes.** A name table for the 11 values above, each starting
  at 1.0; `SoundClass=ActVO`/`CinematicDialog*` route to the voice bus,
  `GameMusic` to the music bus, `Ambient*` to the ambience bus. The
  `SoundClassesAndModes.Default` asset is absent, so `SeqAct_SetSoundMode`
  can only flip the table once that asset is found or the values are copied
  into the runtime.
- **Streaming.** Keep all IMA SFX/dialogue in memory (18.5 MB of encoded
  data); stream the 10 Vorbis music files from the memory stick through a
  48 kHz ring and decode one bar ahead. Ambience loops stay resident with
  IMA (8.7 MB).
- **Subtitles.** All 110 dialogue waves carry subtitle records
  (`Subtitles`/`LocalizedSubtitles`); `SpokenText` is empty in this cook. The
  dialogue set is 108 cues, 411 s. The runtime should emit the records
  through the HUD/Scaleform path when it exists; the audio mixer does not
  need to block on it.
- **Dialogue and music requests.** Kismet `SeqAct_Speak` (14 actions),
  `SeqAct_PlaySound` (119) and `SeqAct_PlayMusicTrack` (8) all resolve to a
  `SoundCue` through the fields the tool already reads. Matinee
  `InterpTrackSound` and `AnimNotify_Sound` are the two remaining data
  sources; the 35 first-frame Matinees in this level have no sound track,
  and the pawn's AnimSets are not evaluated yet, so neither fires in the
  900-frame run.

## Runtime

`src/core/audio_runtime.{h,cpp}` is the cue evaluator and mixer;
`src/core/natives_audio.cpp` registers the engine natives and the Kismet audio
actions; `src/vita/audio_out.{h,cpp}` is the Vita output. The host probe enables
it with `--audio-trace` and records the mix with
`--audio-wav ../amr-data/audio-out/world.wav`; `amr_audio --wav-stats FILE`
prints the duration, peak and RMS per second.

### Cue evaluation

Every `Engine.SoundCue` object is captured on first use (the same tagged
fields as the converter; no cooked XMA2 payload is read on the target). The
plan walk follows the classes in this cook:

| Node | Runtime behaviour |
|---|---|
| `SoundNodeRandom` | Weighted pick (uniform when every weight is 0); `bRandomizeWithoutReplacement` keeps a per-cue used mask and resets it when all children have played. |
| `SoundNodeModulator` | One volume draw in `[VolumeMin,VolumeMax]` and one pitch draw in `[PitchMin,PitchMax]` per play. |
| `SoundNodeMixer` | Starts every child together; `InputVolume[i]` multiplies the child's volume. |
| `SoundNodeConcatenator` | Starts children in order; each child's start time is the sum of the previous leaves' durations (`InputVolume` applies). |
| `SoundNodeLooping` | `bLoopIndefinitely` sets an infinite loop; otherwise `LoopCountMin/Max` is drawn and multiplied into the enclosing count. The loop seam is the manifest's `loop_begin`/`loop_length`. |
| `SoundNodeDelay` | Uniform draw in `[DelayMin,DelayMax]` (seconds) before the subtree. |
| `SoundNodeAttenuation` | Carries `bSpatialize`, `bAttenuate`, `RadiusMin/Max`, `dBAttenuationAtMax`, `DistanceModel` and the LPF radii into the leaf. |
| `SoundNodeWave` | The converted asset named by `(package, path)` in `audio-manifest.txt`; `Volume`/`Pitch` multiply the cue's multipliers. |
| `SoundNodeWaveParam`, `SoundNodeDistanceCrossFade` | No such node exists in the first level. WaveParam is silent until a parameter is set; DistanceCrossFade takes the first input. |

The cue's `VolumeMultiplier`/`PitchMultiplier`, the caller's volume and the
`SoundClass` table volume multiply at play. The class table starts at 1.0 for
every name in this level; the `SoundClassesAndModes.Default` asset is not in
the cook (already recorded above), so `SeqAct_SetSoundMode` logs its target and
changes nothing. The listener is `PlayerCamera.CameraCache.POV`, with the
pawn's eye (`Location + BaseEyeHeight`, controller yaw/pitch) as the fallback;
game mode passes the follow camera explicitly. Distance gain uses the linear
model (0) in the first level and falls back to dB interpolation (1) or a 1/d
curve (2) for other values. Pan is the source direction against the listener's
right vector at constant power. The LPF radii are carried but the one-pole
filter is not applied; that is a divergence row.

Every voice has sample rate, channels, cursor, loop points, volume, pitch,
fade, source location and owner. The deterministic generator is a splitmix64
stream seeded per run; the same play order therefore makes the same random,
modulator and delay choices on the host and on the ARM build.

### Natives and callbacks

| Native | Behaviour |
|---|---|
| `Engine.Actor.PlaySound` | Starts a 3D instance at the actor (or `SoundLocation`); the return value is void in this cook. |
| `Engine.Actor.CreateAudioComponent` | Creates an `Engine.AudioComponent` object, stores `SoundCue`, optional `ComponentLocation`, and plays when `bPlay`. |
| `Engine.AudioComponent.Play/Stop/IsPlaying` | Start, immediate stop and query the instance attached to the component. |
| `Engine.AudioComponent.FadeIn/FadeOut/AdjustVolume` | Linear fade/adjust over the given duration; a fade to 0 finishes the instance. |
| `Engine.AudioComponent.SetWaveParameter/SetFloatParameter/ResetToDefaults` | Store the parameter (WaveParam has no node in this level). |
| `Engine.AudioDevice.SetSoundMode` | Returns true and logs the mode; no class asset exists. |
| `Engine.SoundCue.GetCueDuration` | The cue's tagged `Duration`, else the evaluated plan's length. |

Natural end runs `OnAudioFinished` on the owning `AudioComponent` and, for a
Kismet request, fires the action's **Finished** output. `Stop` fires
**Stopped**. The engine bodies for `SeqAct_PlaySound` and the audio component
are C++ in the game, not UnrealScript, so `SeqAct_PlaySound` would otherwise
hit the shared Kismet "latent action needs a system" path and fire its outputs
at activation. `natives_audio.cpp` gives the class an Activated entry and
swaps the level's instances to a copy whose chain skips `SeqAct_Latent`, with
`bAutoActivateOutputLinks=false`; Kismet then waits for the mixer and the
Finished output fires at the natural end. This is runtime-side and does not
touch `src/core/kismet.cpp`.

`SeqAct_PlayMusicTrack` and `SeqAct_SetSoundMode` are non-latent; their
activation count is polled once per tick (the two are cheap to poll; all
others are not). `TheSoundCue=None` stops the active `GameMusic` beds.
`AmbientSound` actors with `bAutoPlay` start their `AudioComponent.SoundCue`
on the first tick after their level streams in, which is the engine's
`UAmbientSound::PostBeginPlay`; they are stopped when the actor leaves or the
run ends.

### Mixer and files

The mixer decodes IMA ADPCM on demand (one 512-frame block per voice, 260 B
per channel) and Vorbis through the vendored public-domain `stb_vorbis`
(`third_party/stb_vorbis.c`, wrapper `stb_vorbis_amr.c`). It linearly
resamples to the output rate (48 kHz), downmixes 4-channel waves as front L/R
plus 0.707 rear L/R, applies volume, fade, distance and constant-power pan,
clamps to s16 and writes the block for the tick. Music is decoded from the
file through `stb_vorbis_open_filename` and never loaded as PCM; only the
decoder state and 4096-frame buffers are resident (see "Vorbis decode ahead of
the mixer" below). IMA files are loaded whole
on demand: the six first-level ambience loops are 2,368,340 B of encoded data
and stay resident while their actors play. No asset is evicted in this level
(it would only start above 24 MB resident and never unpin a playing voice); a
music bed is opened on play and closed at stop, and its file is read by the
decoder as it plays.

The host records the same per-tick blocks to a WAV:

    ./build/host-af/amr_world ../amr-data/packages --ticks 900 \
        --audio-trace --audio-wav ../amr-data/audio-out/world.wav
    ./build/host-af/amr_audio --wav-stats ../amr-data/audio-out/world.wav

Measured on the 900-tick run: 1,440,000 frames / 30.000 s, overall RMS
0.0195, peak 0.155; every second is non-silent (RMS 0.0187..0.0200). Six
ambience cues start at frame 57 (the frame `Chapter1_L1_Sound_01` becomes
visible) and the fireplace cue is empty; no ambience finishes inside the run. A one-shot first-level cue played by the host
diagnostic (`--audio-test FOLEY_Steps.sfx_fs_brick01_Cue`) starts at frame 30,
ends at frame 34 and logs `callback ... output=OnAudioFinished`. The Kismet
diagnostic (`--audio-request`) activates the level's
`SeqAct_PlaySound_0` (the request the Matinee event is supposed to make): the
architects cue starts at frame 30 and ends at frame 137 with
`callback ... output=Finished`.

### Vorbis decode ahead of the mixer

A music bed used to decode 4096 source frames inside the tick that needed them,
every third tick, and to resample them with out-of-line helpers. Together those
two costs are the whole 5.3 ms/tick that the checkpoint piano/cello bed added to
the console mixer (`console-att2-6554f26`: 9.014 ms/tick with the music, 3.7
without). Host CPU time on the 900-tick `chapter1_progress` route with that bed
resident splits the voice about 54/46 between `amr_vorbis_read` and the
per-frame sampling (26.7 ms and 22.9 ms in one session, over 909,312 source
frames and 985,600 output frames).

The decoder now runs on a thread of its own, ahead of the mixer:

- `VorbisPrefetch` (in `audio_runtime.cpp`) owns the stream after
  `open_vorbis`. It keeps a four-block ring of 4096-frame interleaved float
  blocks (32 KiB each for stereo) plus one scratch block, and a mutex plus one
  wakeup channel: `std::thread`/`condition_variable` on the host, SceKernel
  thread/mutex/semaphore on the Vita (priority `0x60`, 64 KiB stack, all user
  cores, mirroring `src/vita/skin_workers.cpp`).
- `AudioMixer::ensure_vorbis` swaps the next block into the voice buffer. The
  mixer touches the decoder itself only when the queue is empty and no block is
  in flight, which is the previous synchronous read; if a block is in flight it
  waits for that one block rather than read the stream twice, so no frame can
  be duplicated or reordered. Content therefore does not depend on scheduling:
  the delivered PCM sequence is the same as the inline version.
- A loop wrap asks for a rewind (generation counter, queue dropped, seek done
  by whichever side holds the lock with no read in flight). A failed thread or
  mutex creation leaves the synchronous path in place.

The per-frame sampling path is inlined: one range test per output frame,
two- or four-channel reads straight from the block with the same interpolation
expression and the same three cases (a frame retained across a refill, an
indexed frame, silence past the block). The three `ensure_vorbis` calls and four
`source_sample` calls per frame, each of which re-tested the codec name, are
gone.

Measured on that route, nine alternating pairs in one session, per-thread CPU
time (the shared host's own speed drifted by 1.5x between sessions, so only the
ratios transfer): mixer 148.9 -> 96.7 ms per 900 ticks (0.166 -> 0.107 ms/tick,
-35%); the music voice itself 49.6 -> 12.4 ms (0.055 -> 0.014 ms/tick, -75%),
of which 23.1 ms of decoding now runs on the other thread. The 30 s WAV stays
byte-identical to the parent (`92d06c7d...`), as does the audio event trace; a
3000-tick run that crosses the track's loop point is also byte-identical, and
an ASan build that had to decode one block inline because the queue was empty
still produced that hash. Memory: five 32 KiB blocks per Vorbis voice instead of
one, plus a 64 KiB thread stack on the Vita.

### Game clock and threaded rendering

Use `--audio-thread 1` on the host or `audio_thread 1` in Vita's `run.cfg`.
The default, `0`, renders the same tick packets inline. The game thread
evaluates cues, allocates/steals instances, applies fades, and owns all
`bIsPlaying`, `OnAudioFinished`, and Kismet `Finished` updates. At the end
of each game tick it publishes the frame number, sample count, listener and
ordered voice commands. The renderer owns codec state, resampling, attenuation,
panning and PCM. It only receives immutable asset pointers and value data.
In threaded mode the mixer decodes Vorbis on its own thread as well as IMA.
The inline mode retains its Vorbis decode-ahead helper.

The game clock uses the same fractional samples-per-tick accumulator as the
original mixer. A leaf starts after the same sample-rounded delay and ends
after crossing the cooked loop/end sample at its chosen pitch, or on its
terminal fade step. The clock batches identical rounded cursor/envelope
increments within each floating-point exponent to preserve the legacy
sample boundary without running a sample mixing loop. An instance finishes
after its last leaf, and callbacks run in the same game tick after all due
instances are retired. Callbacks that start a sound feed the next packet.
Decoder failures can silence output while the game deadline still follows
the cooked duration.

Up to 64 packets can queue before the game waits for space. The same
packet order is used for WAV capture and for output. Host `--audio-levels`
waits for each packet so voice diagnostics stay in trace order. End of run
joins the mixer before closing the Vita port or writing the host WAV.

### Vita output

`src/vita/audio_out.cpp` opens
`sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, 1024, 48000,
SCE_AUDIO_OUT_MODE_STEREO)` and drains a 16,384-frame lock-free ring from a
dedicated thread (priority `0x40`, 16 KiB stack, all user cores). One grain is
1024 frames = 21.3 ms. The ring holds 341 ms and drops new frames when
full. Threaded mode primes at 8,192 frames (171 ms at 48 kHz), then drains
a grain at a time. If the reserve runs out, it counts the padded grain
and each silent grain submitted while the reserve refills. Inline mode primes at one grain and sleeps when
the ring is empty. Long stalls can exhaust the reserve, and sustained
production below 48 kHz will eventually do so. The app reads converted game
assets from `ux0:data/amr/vita-audio`.

For a device A/B on the same input tape, log clean game-thread tick times,
mixer `runClocks` and queue peak, output underrun/padding/drop counts, and
the tick of each Kismet `output=Finished` callback. Use separate profiled
runs if collecting exclusive attribution.

The headless Vita3K run `20261114T114843` (900 ticks) opened the port and
pushed 1,439,998 frames; the thread played 1,357,631, with 546 underruns and
82,367 overruns. The mix took 11,380.17 ms (12.645 ms per tick) while the host
was loaded; an earlier identical run (`20261114T112818`) measured 2.515 ms per
tick, so the emulator range is 2.5–12.6 ms depending on host contention. The
seven `audio f...` lines are byte-identical to the host run (same cues, waves,
volumes, spatial flags and frame numbers). These are emulator figures, not a
PSP2 measurement.

The `mode=game` run `20261114T112913` (120 autopilot frames, the follow camera
feeding the listener) reports `game result ok`, the same six ambient starts at
frame 57 and 1.506 ms per tick of mixing; its `audio out` line shows the port
opened and 108,671 frames played. The runner reports "end marker not reached" because the
game branch exits with `sceKernelExitProcess` before the headless
`autoexit file present` line; the app log and the game result are complete.

### Heap and measured cost

Host allocator, 900 ticks, `--memory`: the audio runtime adds 819,344 B after
startup (the 976-row asset map, cue capture and component tables) and
3,291,824 B at the end with the six ambience loops loaded (2,368,340 B of IMA
plus the same metadata and the trace buffer). The host mix is 92.56 ms over
900 ticks (0.103 ms per tick); the tick loop is 0.300 ms per tick with audio
against 0.196 ms without, so the measured added cost is 0.104 ms per tick. The
mixer is CPU-only: IMA decode is a few operations per sample, Vorbis runs only
for music. No ATRAC9 decode or hardware codec path is used.

### Unit tests

`tests/unit/test_audio_runtime.cpp` adds nine cases: deterministic random,
weighted no-repeat selection, modulator/random plan, mixer+concatenator
offsets, looping+delay, a full IMA play to the instance finish event, fade and
stop, WAV round trip, capture and instance volume. `amr_unit_tests` reports 232
cases, 0 failed.

### The Matinee event-track regression (checked, not edited)

The 06:39 `build/host-n` log's single PlaySound request came from the
`Sound_Violinist` remote event. The event is still in the data:
`Chapter1_L1_LSP_Market...Main_Sequence.InterpData_21.InterpGroup_2.InterpTrackEvent_0`
has one key, `Time=0.000`, `EventName=Sound_Violinist`; its output links to
`SeqAct_PlaySound_0`, whose cue is
`SFX_London_L1.sfx_london_l1_architects01_Cue`. The committed Matinee runtime
(`197a87b`, 07:30, after the 06:39 build) starts every play at `Position=0`
and `fire_events()` only fires a forward key when `t > prev`; a key exactly at
0 is therefore never crossed on the first update or any later one. That is
the regression against the 06:39 build, not a change after it. The fix belongs
to the Matinee owner: treat the first update as a jump (or initialise the
cursor just below 0 / use `t >= prev` when no update has run) so the frame-0
key fires once; the audio side already receives the resulting
`SeqAct_PlaySound` and plays it with the Finished callback. No `matinee.*`
line was changed here.


## Implementation status

The runtime section above supersedes the earlier "what the runtime should
implement next" list: the cue evaluator, natives, Kismet actions, ambient
auto-play, mixer, WAV capture, Vita output and tests are in place. Matinee
`InterpTrackSound` and `AnimNotify_Sound` are still outside this file's
ownership; the audio runtime exposes `AudioRuntime::kismet_music` and
`Actor.PlaySound` for whoever wires them.

## Limits of this inventory

- The 110 dialogue waves are in the 11 `_LOC_INT` packages. Only the INT
  locale is unpacked; the DEU/ESN/FRA/ITA/JPN packages are not part of this
  set.
- `SoundClassesAndModes.Default` (the `SeqAct_SetSoundMode` target) is not in
  the cooked packages; no sound-class volume asset is read.
- The one `FirstNode=None` cue is silent by data; the fireplace actor's sound
  may be attached elsewhere in the original.
- Two music actions have no cue (fade/stop); they are actions, not tracks.
- No sound track is active in the 35 first-frame Matinees, and no
  `AnimNotify_Sound` runs because the animation tree is not evaluated yet.
- Clipping is measured on the decoded PCM; the host cannot listen. 51 waves
  contain full-scale source samples; none was added by the conversion.

### Output diagnosis and host regression checks (BH)

IMA files are channel-major over the whole file, not block-major over channels.
The mixer now gathers block `b` of channel `c` at `(c * blocks + b) * 260`,
decodes each channel and interleaves its cache. At fractional source-frame 511,
interpolation uses the next block's little-endian header predictor, rather than
zero. Invalid/truncated next blocks still contribute silence and fail at decode;
the end of a one-shot still interpolates toward silence. Full-file decode tests
cover mono/stereo/quad, multiple blocks, partial tails and pitch 0.5.

`audio_pcm.h` contains the exact float-to-s16 conversion used by the mixer and
the Vita test tone. The host unit test checks tone bytes, clipping, interleave,
ring wrap and partial-grain padding. `tools/analyze_audio_wav.py before.wav
after.wav` (numpy required) reports per-channel RMS each second, peak, DC,
full-scale fraction, averaged spectrum and output-frame boundary deltas. Its
512-frame output phase is not a resampled voice's 512-source-frame phase.

For a separately authorized hardware experiment, set `mode audio-test` in
`run.cfg`. This emits 240640 frames (5.013 s) of continuous 1 kHz stereo at
peak 8192 (-12 dBFS), then exits, with no assets, world or skin workers. It
uses the same MAIN/48 kHz/stereo/1024-frame port, drain thread, s16 conversion
and output buffer as gameplay, bypassing the producer and ring. The log records
actual port config, explicit 32768/32768 volume setup, completion and errors.
A clean tone isolates remaining trouble upstream in content/mixing/queue timing
under gameplay load; crackle in the tone isolates it downstream in the port,
buffer interpretation/lifetime, device or physical output. This is a proposed
experiment, not hardware audio acceptance. SDK headers document unity volume
as the open-port default; explicit volume setup alone is not a proven fix.

### Level audit (BH follow-up)

`amr_world ... --audio-levels --audio-wav FILE` enables opt-in unity asset
measurements, cooked cue/node factors and per-voice/tick gain, distance, pan,
fade, master, RMS and peak records. All levels use linear amplitude; the old
`volume=750` start event is `0.75 * 1000` for display, not a cooked integer.
Cue VolumeMultiplier/PitchMultiplier are now included once in the leaf plan.
The active DistanceAlgorithm byte enum is read instead of the deprecated
DistanceModel; algorithms 0–4 follow the original evaluator's linear, log,
inverse, reverse-log and natural-sound arithmetic. Linear attenuation reaches
zero at RadiusMax; the -60 dB value is not a universal floor. Reverse (5) and
non-normal DistanceType shapes remain outside this implementation's fidelity
coverage. The audited route uses only Linear/Normal. The equal-power panner is
still an approximation; its centre gains are .707/.707, not a -60 dB loss.

The original executable class registration/constructor `sub_8249B9B0` /
`sub_8249BBB8` identifies the attenuation vtable; its parse entry
`sub_824A8A38` computes distance directly from positions and dispatches to
`sub_824A6990`. The latter cuts linear attenuation to zero outside RadiusMax;
its NaturalSound branch uses dBAttenuationAtMax. Public UDK script declarations
also distinguish active DistanceAlgorithm/DistanceType from deprecated
DistanceModel. No unit conversion or per-mille source volume is indicated.

The host listener now refreshes from the player camera every tick, while an
explicit renderer listener remains authoritative. The audited 900-tick
checkpoint/chapter1_progress route never approaches any of its seven active
sources' authored ranges: corrected output is silence. Previously the cached
listener incorrectly kept the tractor just inside its radius, producing a low
rumble. This is not proof that the attended walk was faithfully reproduced or
that its missing nearby sound is resolved. `--audio-listener 38696 808 116076`
is a separate diagnostic at 100 units from the violin, changing no pawn state;
it produces a healthy waveform with the original asset, cue gain and master 1.

`amr_audio --decode --packages DIR --out NEWDIR --wave PACKAGE.OBJECT
--compare-ima-dir STAGEDDIR` compares original XMA decode levels with staged
IMA and re-encodes to test exact file identity. Repeat --wave for several assets.
It writes source/IMA WAVs only under NEWDIR and reads STAGEDDIR. The seven
active source comparisons are byte-identical when regenerated; their original
PCM and decoded IMA RMS/peaks agree to normal codec error. No normalization,
attenuation, volume filter or extra PCM scaling occurs in conversion.

### Source provenance and the two meanings of “non-spatial”

`--audio-levels` placement rows now record the entry point, actual source object,
its level, input vector, Kismet action/Targets and instigator. For the checkpoint
route, the violin is Market's SeqAct_PlaySound_0 targeting SkeletalMeshActorMAT_0;
the other six voices auto-play from Sound_01 AmbientSound actors. Rooftop and
General's remote vectors match their original cooked Location tags byte for
byte; they were not introduced by a coordinate decoder or streaming offset.
Alley is about 14,000 units away, not 305,000. No actual PortalVolume or
PortalTeleporter instances are loaded on this route (only class defaults).

The native SeqAct_PlaySound Activated method `sub_826CBA30` distinguishes an
empty target list (client/view-target playback, suppress spatialization) from
explicit targets. The cooked PlayerController.Kismet_ClientPlaySound body
sets bAllowSpatialization=false for that suppression flag. AudioComponent.Play
wrapper `sub_824A3E00` dispatches to `sub_824A2A80`; component evaluation
`sub_824A3118` precedes attenuation-node evaluation `sub_824A8A38`. The latter
skips attenuation AND pan when the component disallows spatialization. A node's
bSpatialize=false alone still applies bAttenuate/radii. Wave parse
`sub_824A8538` preserves that attenuated volume; it does not undo it for stereo.

The runtime now applies this component-level gate to the resolved plan and
marks no-target requests explicitly listener-relative. It preserves distance
attenuation for located, non-panned cues. An explicit target in another loaded
level uses that actor's world Location, without substituting the instigator or
adding a package-coordinate offset. These rules do not make the naturally
started parked AmbientSound beds global: their components allow spatialization.
The real cooked General action SeqAct_PlaySound_65 has no Targets and is linked
from audio_door_open/audio_cin_alley remote events. Neither activates it in this
900-tick checkpoint replay. Explicitly invoking that action in a separately
labelled diagnostic produces RMS -41.04/-41.68 dBFS and peaks -25.38/-24.72,
with no gain change; it must not be represented as a natural-route result.
Making those beds audible unconditionally would change their authored activation
or attenuation semantics. Their expected checkpoint activation remains unresolved.
