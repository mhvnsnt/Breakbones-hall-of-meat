# SP00 audio (GOG 41238, PC v536/43)

## Host cook

Start with the [expanded scripts and seven maps](ME_GOG_41238.md) in
`$D/plain`, and the original `game/TdGame` and `game/Engine` trees. Use
the host dependencies in that document. No FFmpeg, external Vorbis library
or console is needed. Run from the source root with **new** language
directories; the output, expanded packages and reports are private data.

```bash
D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data
B=$D/wt-audio-build
O=$D/wt-audio-out
P=$D/game/TdGame/CookedPC/Maps/SP00
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$B" --target me_cook_audio amr_unit_tests -j 8
python3 -B tools/me_unpack.py -o "$B/loc" \
  "$P"/Tutorial_{p,Aud}_LOC_{FRA,int}.upk
"$B/me_cook_audio" "$D" "$O" --loc "$B/loc" --lang FRA --lang INT
(cd "$B" && ME_AUDIO_DATA_ROOT="$D" ME_AUDIO_BANKS="$O" ./amr_unit_tests)
```

Both languages are the default. For a single bank pass one `--lang` and
expand only that language. `--loc` defaults to `$D/plain`. The optional
retail unit case needs **both** banks; it boots `MeRuntime` in runtime
mode without streaming any additional UPKs. The cooker itself checks each
selected bank, including each live cue graph, the on-disk IMA files and
the 48 kHz stereo output. See `$O/report.txt` for counts, sample peaks,
PCM fingerprints, durations and storage. Hint 4 has identical source
Vorbis in FRA and INT; the language comparison uses Celeste's Hint 5.

## Observed layout

- After NetIndex, PC property tags are LE. Bool tags use a four-byte
  value, Byte tags have no enum-name suffix. `SampleRate`, `NumChannels`,
  `Duration` and `SampleDataSize` describe the source PCM. `Subtitles` is
  an array of `Text`/`Time` records. The SP00 banks have 22 FRA / 24 INT
  subtitle entries and no nonempty `SpokenText`. Text is inventory data,
  not a subtitle renderer or an extra field in the playback manifest.
- After `None`, four inline `FByteBulkData` records occur in order:
  RawData, CompressedPCData, CompressedXbox360Data, CompressedPS3Data.
  Each header is four LE `uint32`s: flags (zero), byte count, stored size
  (equal to count) and absolute offset after the header in the expanded
  package, even when empty. Data follows its own header. Only the second
  bulk is populated here: `OggS` at tail + 32, then 32 bytes of empty
  records after the stream. PCM16 RIFF is supported but not observed.
- `TdGame` already carries the shared character, parkour and material
  sounds. The map exports plus `TdGame` and the nine localized waves give
  471 cues and 1,820 waves. Five shared cues have no FirstNode, and five
  FaceFX and two ambience graphs have no connected wave. These are not
  failed imports. No SP00 cue has a music group; the cooker separately
  includes the original `A_M_Menu.Menu.Menu` loop to test music. It does
  not assign music to SP00 or load the menu graph in the game. The training
  has no music, as on the PC: none of its seven packages names a music cue.
- PC `SoundGroup` leaves route to `Music`, `SFX` or `VO`. Modulation and
  delays use the authored uniform distributions. The existing plan has
  scalar radii and loop counts, so those use distribution midpoints.
  Unimplemented `TdSoundNode*` effects remain mixer pass-through nodes.
  Explicit null child slots are removed with their matching coefficients.
- `stb_vorbis` decodes in memory. `ima_encode` keeps source rates and
  channels, with 260 bytes per 512 frames per channel, channel-major.
  There are at most 128 files per leaf directory. Identical bytes share
  files, not manifest keys. `disk_bytes` sums files plus manifest, without
  filesystem allocation rounding. `max_cached_ima_bytes` counts every key
  once, not graph/allocator overhead. The mixer loads IMA on demand.

## Campaign surround waves

The host cooker accepts three to eight channels in [Vorbis I order, section 4.3.9](https://xiph.org/vorbis/doc/Vorbis_I_spec.html).
It validates the original sample count and rate before folding to stereo.
Each left or right speaker feeds its own side. Centre, rear centre and LFE
each feed both outputs at 1/√2, preserving the power of an isolated input.
These gains are a cook choice. The PC low-pass probe only measures mono filtering.

Mix in float and reduce both outputs by the same factor if the wave peak
exceeds unity. Quantize once and retain the original rate and frame count.
This keeps the stereo field even for an effect. Mono and stereo sources keep
the existing PCM16 decode and voice/effect policy. PCM16 RIFF remains limited
to two channels because the supported header has no speaker mask.

Run `amr_unit_tests me_audio_cook_` for speaker routing and peak tests.
For retail coverage, cook SP04 set E11 and check that the bank entry for
`TrainRide` has 882001 stereo frames at 44100 Hz. Set E0 covers unchanged
mono and stereo assets and can be compared byte for byte with the prior cook.

## Runtime handoff

Place `$O/FRA` under `ux0:data/MirrorsEdge/audio/FRA` (or use `INT` in both
places). Set options **before `MeWorld::prepare`**, which registers the
audio runtime. If there are existing options, set their `asset_dir` rather
than replacing them.

```cpp
amr::audio_set_options(amr::AudioRuntimeOptions{"ux0:data/MirrorsEdge/audio/FRA"});
```

The bank contains `audio-manifest.txt` and `files/`. No LOC package is
needed on device: each language uses the same `Tutorial_p_LOC` and
`Tutorial_Aud_LOC` keys and exact forced-export paths. The line selects
assets only. The application must separately link the audio output, open
the 48 kHz port, install `amr::vita::audio_out_push` with
`amr::audio_set_output_sink`, and drive `amr::audio_tick`. The host checks
do not exercise SceAudio or measure device memory.
