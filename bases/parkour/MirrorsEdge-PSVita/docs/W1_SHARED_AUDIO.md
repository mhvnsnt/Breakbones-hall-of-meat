# W1 shared effects

The streamed level inventory already pulls in waves referenced from those
levels. A cue owned entirely by AliceGame can still be requested by gameplay
without a converted wave. The optional host cook reads missing-wave records
from a clean W1 replay and follows each matching AliceGame cue to all its
leaves. This includes random variants that did not play during the replay.

## Cook a separate supplement

Use the unpacked PS3 package directory and the output of amr_world with
--audio-trace on the base audio bank. The source must contain AliceGame.upk
and the ordinary core dependencies. The shared cook loads no localized
packages. The locale option has no effect on these samples.

    amr_audio --packages "$PACKAGES" --shared-cues "$BASE_TRACE" --list
    amr_audio --packages "$PACKAGES" --shared-cues "$BASE_TRACE" \
      --convert --ffmpeg "$FFMPEG" --out shared-w1

Choose a new or empty output directory. With a Windows FFmpeg executable
under WSL, use a Windows-mounted working directory and a relative output path.
The cook rejects a missing or empty selection, mismatched cue and leaf names,
partial wave filters and non-IMA formats.

Pass the output to `stage_w1_ps3.py --shared-audio shared-w1` to do the
merge and recook as shown in [W1 on Vita](W1_VITA_GRAPHICS.md).
The output contains audio-manifest.txt and files/shared_N.ima. Each N is the
wave's index in the AliceGame inventory, independent of trace order and
locale. Keep the original manifest header once, check package/object keys
and filenames for collisions, and append the new rows and files before
computing the pack identity. Rebuild derived caches for that identity.
Keep the source log, converted files and gameplay data private.

## Check the cook

Generate one supplement for each of the equivalent FRA and INT replays.
The checker reads both outputs, exercises the selection and output guards
with synthetic trace records, and compares every file hash.

    python3 -B tests/tool/check_shared_audio.py --tool "$AMR_AUDIO" \
      --packages "$PACKAGES" --fra "$FRA_SUPPLEMENT" --int "$INT_SUPPLEMENT"

The W1 combat trace with footstep events used seven cues and 21 IMA files,
totalling 510,640 bytes. This includes nine rock footstep variants. Earlier
replays without those events selected 12 files and 472,680 bytes in either
language. Startup.upk contributed no requested effects. Recheck both
synchronous and asynchronous playback after merging. Audio events change
when a previously empty cue can play, while game state and streaming
events should remain identical.
