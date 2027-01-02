# Offline PS3 audio and localized voices

Use the expanded UPKs from [the PS3 cook](COOKED_PS3.md) and a POSIX host
build. The converter detects the wave format from the data. The default
voice locale remains `INT`. FFmpeg is an external host program. Playback on
the Vita still uses the existing IMA ADPCM and Vorbis paths.

## Run the converter

Set `WORK` and `BUILD` as in the package guide. Select a fresh, private
output directory for every run. The converter writes a manifest, cue
and request inventories, and audio files under that directory.

```bash
cmake --build "$BUILD" --target amr_audio
AUDIO="$BUILD/amr_audio"
UPKS="$WORK/ps3"
"$AUDIO" --packages "$UPKS" --level-prefix Chapter1_L1_ --list
"$AUDIO" --packages "$UPKS" --level-prefix Chapter1_L1_ \
    --convert --out "$WORK/london-int"
"$AUDIO" --packages "$UPKS" --level-prefix Chapter1_L1_ \
    --locale FRA --convert --out "$WORK/london-fra"
```

The same commands accept the project's expanded Xenon UPKs. Set
`--ffmpeg PATH` if FFmpeg is outside the search path. The default format
uses IMA for dialogue and effects and Vorbis for music. Review the
exit status and the final failure count before using any output.
`--wave` and `--limit` produce partial manifests for tests.

## How voice selection works

Pass `--locale FRA`, `DEU`, `ESN` or `ITA` with both the selected and
`_LOC_INT` packages present for the level prefix. The host links the INT
gameplay data first. It reads localized waves separately, checks a
one-to-one mapping by package and full object path, and substitutes
the localized audio while preserving the original cue graph, volume,
pitch, category, manifest identifiers and file numbering.

For example, the source package `Chapter1_W1_Cin_121_LOC_FRA` contains
`VO_Alice_FRA.1_2_1_A_Alice`. The corresponding runtime lookup uses
`Chapter1_W1_Cin_121_LOC_INT` and `VO_Alice.1_2_1_A_Alice`. Both
names must match after removing the locale from the namespace and
changing the package suffix. The leaf name alone is insufficient.
An ambiguous, unmatched or incompatible voice fails the cook before
any audio files are created. Without `--quiet` the converter lists the
mapping for inspection.

Either spelling works with `--wave`. For a single-line check, run

```bash
"$AUDIO" --packages "$UPKS" --level-prefix Chapter1_W1_ --locale FRA \
    --wave Chapter1_W1_Cin_121_LOC_FRA.VO_Alice_FRA.1_2_1_A_Alice \
    --convert --out "$WORK/french-line"
"$AUDIO" --packages "$UPKS" --level-prefix Chapter1_W1_ --locale FRA \
    --wave Chapter1_W1_Cin_121_LOC_INT.VO_Alice.1_2_1_A_Alice \
    --compare-ima-dir "$WORK/french-line" --decode --out "$WORK/french-check"
```

Check for `encoded_identical=1`. This changes spoken audio only. Subtitle
strings, mouth animation and the timing authored in the level remain
unchanged. Voice durations can differ between locales.

## Source format and checks

The studied PS3 packages use a fourth inline bulk record after three
empty records in the native `SoundNodeWave` tail. Four big-endian
lengths precede the nonempty MSF containers. The checked layouts are

| Channels | Nonempty slots in sequence | Source |
| ---: | --- | --- |
| 1 | 0 | One mono MP3 |
| 2 | 0 | One stereo MP3 |
| 4 | 0, 2 | Two stereo MP3 streams |
| 6 | 0, 1, 2 | Three stereo MP3 streams |

Each MSFC or MSFD type-7 header is 64 bytes. The reader verifies bulk
offsets and byte counts, checks the sample rate and channels, walks the
MPEG-1 or MPEG-2 Layer III packet headers, and requires all groups to
have the same decoded length. When available, `RawPCMDataSize` is
checked against that length. The reader allows up to 2,048 extra sample
frames for codec padding. The converter decodes each group independently,
verifies its PCM size and interleaves groups in slot order. It retains
complete packets. Gapless looping and sample-level lip sync still need
playback checks.

## Measured coverage

The BLES01265 inventory includes 49,239 MSFC waves, one MSFD wave and
one empty export. The 49,240 valid waves contain 49,415 MP3 streams.
The same empty export appears in both editions in
`Chapter2_W1_Ice1_01_S`. These totals count repeated waves in different
packages and include the localized packages.

| Scope | Valid waves per edition | Xenon XMA2 bytes | PS3 MP3 bytes |
| --- | ---: | ---: | ---: |
| All expanded packages | 49,240 | 892,973,056 | 586,126,782 |
| London INT inventory | 976 | 17,743,872 | 11,911,334 |
| W1 INT inventory | 3,265 | 58,091,520 | 35,431,370 |

These sizes measure the encoded payloads before Vita conversion. Eight
independent PCM checks covered the MSFD wave, a two-packet UI sound
and the 1, 2, 4 and 6 channel paths. The original eight-wave Xenon
control produced identical files before and after the change, with
default or explicit INT.

The PS3 conversions used FFmpeg 4.4 and the default IMA/Vorbis selection.
The following byte counts exclude manifests, logs and other metadata.

| Scope | Files | INT bytes | FRA bytes |
| --- | ---: | ---: | ---: |
| London | 976 | 30,936,362 | 30,034,422 |
| W1 | 3,265 | 88,346,516 | 88,042,316 |

London converted in one pass. In W1, one WSL call to the external
FFmpeg process timed out. The same wave converted successfully in a
separate run. The combined manifest had all 3,265 unique numbered files.
Neither run reported any duration mismatch. The 28 very quiet W1 waves
come from four repeated sound effects. All 28 corresponding Xenon waves
also had a peak of at most 2 on the 16-bit scale.

For each edition, all 839 localized wave keys in the 169 translated
packages mapped to INT in each of FRA, DEU, ESN and ITA. The three
additional INT-only packages carry no wave exports. FFmpeg converted
all 110 French London waves and all 55 French W1 waves on each edition.
The 165 French IMA files occupied 8,450,520 bytes from PS3 and 8,472,360
bytes from Xenon, a difference of 0.26% after conversion. All keys,
filenames, sample rates and channel counts matched. The decoded lengths
differed by at most 1,024 sample frames.

For each PS3 test set we combined the translated voice rows with the
unchanged INT effect and music rows. All manifest keys were preserved.
The cue and request inventories were byte-identical across the two
language variants. The W1 graph still reports 50 missing edges on both
editions.

## Follow the voice through the mixer

The streaming linker can leave a classless placeholder when a cue
references a wave in a localized package that is absent from RAM. It
retains the outer chain and the package import table. Live cue capture
checks the exact `Engine.SoundNodeWave` import and its full path. The
mixer looks up that path under the cue's package plus `_LOC_INT`, even
when the manifest selects French samples. The original attenuation
node and cue gain still apply. Missing assets remain silent. This also
works with existing Xenon manifests.

For the directory layout in [the package guide](COOKED_PS3.md), run
the public checkpoint route without injecting a test sound.

```bash
for lang in int fra; do
    "$BUILD/amr_world" "$WORK/check-$lang/packages" --start checkpoint \
        --route chapter1_progress --ticks 900 --release-packages \
        --audio-levels --audio-trace --pawn-bit-hash \
        --audio-wav "$WORK/london-$lang.wav" > "$WORK/london-$lang.log"
    grep -E '^audio f[0-9]+ start cue=.*DocUp\.VO_' "$WORK/london-$lang.log"
done
```

In the earlier run all six DocUp requests lost their wave at capture.
The host regression now requires six audible starts, the correct import
paths and the following gains on Xenon INT, PS3 INT and PS3 FRA.

| Speaker | Start ticks | Graph gain | Placement |
| --- | --- | ---: | --- |
| Houndsditch children | 122, 370, 465 | 0.4875 | Spatial |
| Alice | 140, 388, 483 | 0.5625 | Listener relative |

All three runs produced the same 900 pawn rows and digest
`34cf2385d773d61a`. The duration of the voice varies by recording.
In a separate 180-tick test, adding `--audio-test 1_1_4_B_Alice_Cue`
started the cinematic line at tick 30 and ended it at tick 121 in
French or 123 in English on PS3 data. This forced line is a diagnostic
for the mixer. The checkpoint route does not replay the intro.
