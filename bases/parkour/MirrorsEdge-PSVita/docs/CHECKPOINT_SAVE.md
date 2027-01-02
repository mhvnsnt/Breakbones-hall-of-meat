# Chapter 1 checkpoints

Host gameplay only uses persistent storage when given `--save-dir DIR`.
`--load-checkpoint` enters the stored map directly. To exercise the title
menu, start `AliceEntry` with that directory and select Continue. The live
Vita game uses `ux0:data/amr/saves/Alice2Checkpoint.sav`. Headless and
autopilot qualification keep storage off. The old `--start checkpoint`
London projection remains independent of persistent storage.

The cooked Save input and its world-time/latent gates remain in charge.
Storage accepts an immutable snapshot at the end of the triggering gameplay
tick. Kismet does not wait for the filesystem before emitting Finished.
There is one I/O worker with at most one waiting snapshot in addition to
the write in progress. A newer waiting snapshot replaces the older one.
The worker writes and syncs a sibling temporary file. The host
atomically replaces the slot and syncs its directory. Vita does
not support replacement rename, so it rotates the last valid primary
to `Alice2Checkpoint.sav.bak`, syncs the device, renames the temporary
file to the primary, and syncs again. Reading falls back to the backup
if the primary is absent or cannot be read or decoded. The scenario drains
the worker at teardown.

## Diagnosing a failed write

The byte count in `checkpoint write FAILED` is the encoded archive size.
An older line with only size and elapsed time cannot identify the failed
operation. The worker now appends `stage` and `rc` for filesystem failures.
Vita I/O calls preserve their raw hexadecimal result. Host and stdio
errors use negative errno. A failed cleanup appends its own stage and
code after the original failure. Until the next poll the worker keeps
the latest success and the latest failure in completion order. If either
occurred more than once, its line includes `count`. A later write failure
does not revoke a previously committed save.

| Stage | What to check |
| --- | --- |
| `save-dir`, `mkdir`, `open-temp` | Destination and temporary file creation |
| `write-temp` | `written` gives the number of bytes accepted before the failure. A return of zero means no progress. |
| `sync-fd`, `close-temp` | The slot and backup are untouched. On Vita the file sync is `sceIoSyncByFd`. A failed sync stops the commit. |
| `stat-primary`, `read-primary`, `stat-backup` | An I/O error stops rotation before either slot is removed. Only a confirmed invalid archive permits `remove-invalid`. |
| `remove-backup`, `rename-backup` | The previous valid primary remains in place. |
| `sync-backup`, `rename-primary` | On Vita the previous valid primary may already be in `.bak`. Preserve it for recovery. |
| `sync-primary` | The new primary has been renamed into place but the final `sceIoSync` failed. Durability is unknown. |
| `open-dir`, `sync-dir`, `close-dir` | The host rename completed before the directory operation failed. |
| `remove-temp` | Cleanup failed. The loader ignores temporary files. |

For a device check, capture both the first save and a second save in the
same slot. Record the full worker result for each, then restart and verify
that Continue restores the newer checkpoint. Host fault injection checks
the write and rotation decisions independently of the Vita filesystem.

## File

AMR uses a little-endian port archive based on the observed logical layout
in TV-0029. It is not a retail Xbox or PC import format. In particular the
owner's PC sample starts directly with snapshot version 3 and companion
0xF223, with persistent data in a separate file.

| Region | Contents |
| --- | --- |
| 0–23 | Retail logical words 0x31 and 0xF20F, AMRC magic, AMR schema version, byte length, IEEE CRC32 |
| 24–0x18fff | Length-framed core revision, pack identity and reflected manager, game-info and controller progression, then 70 chapter-lock words and 0xFF padding |
| 0x19000 onward | Snapshot version 3 and 0xF20F, archived map string, difficulty byte, four UTC timestamp words, checkpoint location, level rows, actor rows, KismetData byte array, and a guarded cue path |

Strings are a 32-bit byte count including NUL, with 0 for an empty string.
Actor data uses the cooked record's reflected declaration order.
References use paths, names use spelling plus instance number, and no
process pointers or host struct padding enter the archive. The CRC covers
the whole file with the checksum word treated as zero. A file larger than
4 MiB, a bad length or CRC, an unsupported version, a foreign core
revision or pack identity, or an invalid subrecord is rejected before
Continue is offered. Sealed packs use their `pack-id`. Unstamped
development packs use a local directory and script-package fingerprint;
changing cooked maps requires regenerating the pack stamp for a sealed
release.

### Wonderland permission backups

AMRC schema 3 ends the variable-length persistent controller blob with
15 boolean bytes (0 or 1), in REQ-0047 order: DoubleJump, Float, Sprint,
Combat, Shrink, Lockon, Aiming, ShowPath, Cat, Sonar, ClockBomb, Hysteria,
Block, Deflect, Dodge. These replace schema 2's two masks. Older AMRC
files are rejected rather than interpreting either old mask as permission
bytes. The retail header words, snapshot version and 0x19000 snapshot offset
are unchanged.

Capture samples live permissions only if the pawn's reflected
`bArchetypeWonderLand` is set. Other forms keep their existing Wonderland
backups. The London start projection takes that flag from the London
archetype template, not the spawn CDO. Restore first reinstates the backup
properties, then copies all
15 values to the live permissions only under the same flag, including
false values. A pawnless capture has no permissions to apply. Neither
`AbilityGot` nor the checkpoint's location grants a permission. This
change does not implement the retail native pawn/archetype swap.

## Restore

Travel selects the saved persistent map. Saved effective level flags are
applied by name and settled before actor reconciliation. The original
adoption order is kept for collision and cooked import identity, and
ongoing Kismet/volume ownership is restored separately. The game-info
progression is made available before BeginPlay, followed by the local
controller’s persistent data after it has a pawn and can rebuild inventory.
Actors use cooked CreateCheckpointRecord and ApplyCheckpointRecord
dispatch. The checkpoint CDO supplies the class filters. Graph state
restores sequence vars, mutable link state, latent and delayed inputs, and
active interpolation state without re-firing LevelLoaded or older
acquisition outputs.

The AMR continuation extension keeps precise simulation time and selected
local movement fields. It is separate from the cooked controller record,
which stores the safe pose, health, objectives, archetype and story dress.
The W1 replay gate uses `--resume-checkpoint-tape` so scheduled input uses
the restored frame number. This is a test mode, not a requirement for
interactive Continue. The save resets the VM RNG to `0x12345678` at cold-load boot, including
title Continue. An independent cold load is deterministic with the same
input. Equality with uninterrupted play is tested at W1 checkpoint 484,
not promised at arbitrary cuts. Actor timers and VM state-frame latents,
LifeSpan, AnimTree and root-motion runtime, particle clocks/RNG, audio
cursors and pending sound completion, pending streaming/asset operations,
and Sphinx brains/general live NPC state are not serialized. Streamed
packages settle from requested flags. Saved overlaps are rebuilt without
re-sending entry events, and motion is discarded if the safe pose moves
the pawn.
