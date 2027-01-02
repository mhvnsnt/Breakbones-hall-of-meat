# tools/console — one console driver, one log parser, one session file

The AW slots between att9 and att15 each copied the previous session's
`driver.py` and edited it. Twice the copy rejected a valid run (`; normal word
on N of M row-frames` on the NPC skin line at att9, `submit_to_vertex_done` in
the GPU window lines at att11) and the coordinator had to patch it mid-slot.
This directory replaces the copies: the driver is shared, and a new slot is a
new JSON file. `sessions/att16.json` was the first slot written that way and
`sessions/att17.json` is the current one.

| File | What it is |
| --- | --- |
| `driver.py` | bind / prepare / install / run / capture / restore / summary / record / plan / make-session |
| `session.py` | loads and validates a session file; computes the plan, the remote paths, the `run.cfg` text and the bindings |
| `logparse.py` | one tolerant parser for `ux0:data:amr/amr.log` |
| `sessions/att14.json` | att14's six-arm session (plus the attended session) as data |
| `sessions/att16.json` | the att16 slot template: `fixed`, `nomips`, `attended` |
| `sessions/att17.json` | the att17 slot template: `fixed`, `attended`; no draft pinned (make-session cooks) |

Host-side only: nothing here opens a session unless a command is run against a
session whose `device` block names a console.

## Session file

```json
{
  "session": "att16",
  "base": "/Users/anezium/vita-j0/madness-spike",
  "out": "amr-data/console-att16-d505ea1",
  "device": {"host": "...", "ftp_port": 1337, "launch_port": 1338,
             "data_root": "ux0:/data/amr", "app_root": "ux0:/app/AMRV00001",
             "log": "ux0:/data/amr/amr.log", "config": "ux0:/data/amr/run.cfg",
             "marker": "ux0:/data/amr/autoexit"},
  "candidate": {"revision": "<sha>", "archive": "build"},
  "pack": {"root": "pack", "manifest": "manifest.json", "revision": "<sha>",
           "pack_id": "<sha>", "verified": 1081, "scene": {...}, "shaders": {...},
           "pack_id_file": {...}, "collision": {...}, "atlas": {...},
           "probes": {...}},
  "trees": [{"name": "london", "root": "london", "manifest": "london-manifest.json",
             "destination": "ux0:/data/amr/alice-london", "set_id": "<sha>",
             "files": 13, "bytes": 1159170}],
  "defaults": {"cfg": "mode game\nautopilot paced\n..."},
  "stills": [{"name": "s1", "witness": "route chapter1_progress stop 4/16 corner",
              "frame": 89, "fast_lead": 200, "fast_poll": 0.5}],
  "bit": {"ref_arm": "fixed", "rows": 900, "host_ref": "build/bit-run.log"},
  "time_guard": 240,
  "expect": {"still_tolerance": 150, "fast_poll": 0.5, "fast_lead": 200,
             "require_scene_mips": true},
  "arms": [{"name": "fixed", "kind": "game", "ticks": 900, "bitdump": 1,
            "autopilot": "paced", "route": "chapter1_progress", "dt": "1/30",
            "grade_mode": "post", "scale": 0.85, "audit": ["normal", 1, 0],
            "stills": true, "keys": [], "end_marker": ["game result"],
            "run_window": 240, "poll_interval": 5.0,
            "expect": {"scene_mips": 1, "bisect": {}}}]
}
```

A paced arm's `run.cfg` is `defaults.cfg` plus exactly its own `keys`. A
non-paced (attended) arm has no autopilot and no route; it carries
`pad_record 1`, a 900 s window and no bit dump, and the session refuses one
without them.

Trees are declared sets the pack tool has no role for: `london` (the five
meshes, three clips and only the textures the meshes name), `npc` (the converter
output whole), `shaders` (the application programs the tracked
`tools/amr_stage_pack.py` does not stage — it knows the five base ones, and the
runtime also loads the character, pre-grade, lean and post programs) and
`probes` (the baked `irradiance.probes` grid). Each has its own manifest with a
set id; prepare uploads them after the pack and verifies every hash.

## Commands

```
python3 tools/console/driver.py <session.json> bind
python3 tools/console/driver.py <session.json> prepare [--dry-run]
python3 tools/console/driver.py <session.json> install <arm>
python3 tools/console/driver.py <session.json> run <arm>
python3 tools/console/driver.py <session.json> record <arm> [log]
python3 tools/console/driver.py <session.json> capture <label>
python3 tools/console/driver.py <session.json> restore [--full]
python3 tools/console/driver.py <session.json> summary
python3 tools/console/driver.py <session.json> plan [--dry-run]
```

`bind` checks every pin (pack id, scene, shaders, cache, trees, candidate) and
writes the arm configs; `prepare` uploads and reads back the pack and the trees;
`plan` prints the same list without touching the device, and `plan --dry-run`
walks prepare against the injected session factory with transfers recorded.

## One slot, start to finish

Everything below runs from the main checkout and uses only this directory. The
session file is the one `make-session` wrote; `<session>` stands for
`amr-data/console-att17-d740a26/att17.json` (att16's `nomips` A/B arm was the
same slot shape with one extra paced arm).

```
# 0. the coordinator grants the slot (owner AMR, alice_return_verified, deadline)
python3 tools/console/driver.py <session> bind          # pins -> run.cfg + bindings.json
python3 tools/console/driver.py <session> plan          # what prepare will upload, no device
python3 tools/console/driver.py <session> prepare       # pack + trees, every hash read back

# 1. the measured arm
python3 tools/console/driver.py <session> install fixed
python3 tools/console/driver.py <session> run fixed
#    root: fixed-s1/s2/s3.png (frames in receipt.json, same F<n> on each overlay)
#          and fixed-after-exit.png; receipt.json fixed startup_phases_ms has the
#          load / link / instantiate / collision / startup lines

# 2. the owner's attended session (post / 0.85)
python3 tools/console/driver.py <session> install attended
python3 tools/console/driver.py <session> run attended
#    root: attended-after-exit.png and attended-pad.txt

# 3. one restore, then the summary
#    set receipt.json after_exit_observed = true (the root's inspection above)
python3 tools/console/driver.py <session> restore
python3 tools/console/driver.py <session> summary
```

`restore` follows the coordinator policy for AMR's own app (AMRV00001,
`ux0:/data/amr`): it returns `run.cfg` and the autoexit marker (removing or
restoring it) with a read-back and **keeps the verified install** - eboot,
shaders, scene, caches, trees and the pack-id marker. It records that state as
`install_retained` with the hashes, so the next `prepare` reads the pack-id
marker plus one read per small file and uploads only what differs: seconds, not
the quarter-hour att16 spent re-uploading the pack. `restore --full` is the old
full revert, for when the owner wants the previous install back.

A paced arm that failed a measurement but exited normally does not block the
next install; `record <arm>` re-applies the same checks to a fetched log when a
parser finding rejected a good run. A run without its end marker blocks the rest
of the slot: stop, inspect, restore.

## make-session

```
python3 tools/console/driver.py make-session \
    --out amr-data/console-att16-<cand> --session-name att16 \
    --template tools/console/sessions/att16.json \
    --candidate <sha> --repo <main checkout> \
    --stage-pack --stage-trees london,npc,shaders,probes \
    --bit-ref <a device log with the same 900 paced rows> \
    --tree london=london:london-manifest.json --tree npc=npc:npc-manifest.json \
    --tree shaders=shaders:shaders-manifest.json --tree probes=probes:probes-manifest.json
```

It does the work the AW tasks did by hand: a private detached worktree at the
candidate sha, the host build with its unit tests, CTest, the 900-tick world,
the two-run determinism check and the 900-row bit dump, the Vita build
(`eboot.bin`, `amr_vita.velf`, the vpk), the pack tool run against that
worktree's shaders and the pinned scene, the two caches and the four trees,
then the session JSON with every pin derived from what was staged, the arm
configs and `bindings.json`, the offline tests of this directory, and
`READY.json` (what is staged, what was checked, the slot to run). Logs and the
archive land in `<out>/build`; `--reuse-pack` keeps an already verified pack.

Both caches whose identity includes the core revision are cooked first, with the
candidate's own host tools: `world.acc` (ACC1 v3, `amr_world --cook-collision`)
and the AMB1 body blobs (`amr_body_cook`) into `<out>/cook/`, as unbound drafts
the pack tool stamps with the staged content id. A candidate that moves
`src/core` therefore never ships a stale cache - att16 failed exactly there,
with every run logging `path build fallback`. make-session then runs the
candidate's own game path against the staged pack, which is a device data root
(`<pack>/data/amr` with `pack-id`, `collision/` and `packages/*.upk` + `*.amb`),
and requires `path cooked` plus the AMB1 line with every startup package on its
blob and no fallback (`build/cache-check.log`); the result is
`checks.cache_identity` in `READY.json` and a precondition of `ready`.

Without `--candidate` it stages nothing new: it takes `--archive` (a built
directory), copies the pack and tree manifests in `--out` and writes the session
from them. That is the offline path the tests use.

The template holds the slot's own facts (arms, stills, expectations) and may
pin the inputs by name: `scene.path` is the scene to stage (`--scene` overrides).
A prebuilt ACC1 world or AMB1 draft set can still be staged with `--no-cook
--collision <file> --bodies-dir <dir>` (or a template `collision.draft`). A
template's per-arm `expected_shader_sizes` is
checked against the staged bytes, so a candidate that changed a pinned program
is refused before a slot opens.

## What the driver keeps from att14 and AW18

- the `slot.json` guard on every device action, and the time guard that refuses
  (does not fail) a launch with less than `time_guard` seconds left;
- a read-back of every upload, one backup per replaced file, and a restore that
  puts the backup back and reads it back (the install stays, see above);
- autoexit handling: paced arms keep the marker, so the run exits by itself at
  its tick cap; the attended arm acquires it (one backup of the operator's own
  file) and removes it, because START quits the run and START is ignored while
  the file exists. Restore puts the original back and reads it back, including
  after a failed attended run;
- the attended arm's live-pad evidence: `pad.txt` fetched GET-only (never
  written, moved or removed), every row validated (six columns, float dt, bytes
  0..255) before it is recorded, `autopilot no`, `pad errors 0`, and
  `stopped_by_start`;
- the after-exit image for every arm that reached its end marker, taken before a
  failed arm raises;
- a recorded non-safety failure does not strand the next arm; an abnormal exit
  does. The attended arm may follow any arm that exited normally in the same
  slot, or run alone after a fresh prepare;
- `record` re-applies the live checks to a log already on the host, no session;
- GET-only fetches for logs and pad transcripts.

## The stills

Each still names the log line it waits for and the frame that line is printed
at. The paced arms hold one FTP session for the whole poll loop and poll at
their `poll_interval` (5 s), but from `fast_from` — or `frame - fast_lead` when
that key is absent — until the still fires they poll at `fast_poll` (0.5 s), so
a grab lands a few frames after its witness instead of up to a base interval
later (att15's s1 landed at F253 that way, outside 89..239). The cadence is
measured from the start of each poll, so a slow fetch never stacks on the sleep.

Every grab is recorded before it is judged: the landed frame, the bracket, the
`while_running` flag and whether the end marker was already in the log. A still
that lands outside its window still leaves its frame in `receipt.json`, and the
PNG overlay prints the same `F<n>`. A still may also declare `min_frame` and
`max_frame`; s3 uses 750 and 860, and its grab must not have seen the exit
marker (att14's s3 landed on frame 861, after the cap, and came out black).

## Log parser

`logparse.parse_log(text)` returns the records by family, the structured views
(`summary`, `windows`, `gpu`, `npc`, `audio`, `shaders`, `scale`, `audit`,
`textures`, `scene_chain`, `scene_mips`, `result`, ...), the lines no rule
matched in `unknown`, and the known lines that carried a suffix in `extras`. A
known line may grow a suffix; an unknown line is recorded in the row and never
fails a run. The textures line matches both the pre-CH form (`B base levels`)
and the level-chain form (`B levels ... mip filter on|off`).

## Tests

```
python3 -m unittest discover -s tests/console -v
AMR_DATA=<checkout>/amr-data python3 -m unittest tests.console.test_logparse -v
```

The tests use a fake FTP/1338 device (`tests/console/support.py`) and log
excerpts in `tests/console/fixtures/`; no console, no capture device, no game
data. `tests/console/test_att16_plan.py` and `test_att17_plan.py` run the
produced sessions against the fake (skipped when the session directory is not on
this host). The restore modes, the retained-install resume and the two cache
cooks each have their own cases (`test_driver.py`, `test_make_session.py`).

## Headless world measurements

`de-w1-headless.json` is an offline `make-session` template with four bounded
240-tick arms: W1 startup and the explicit first-fight-area startup set, each
with clean/exclusive twins. It stages only the scripts, fourteen required
level packages and canonical Coalesced config. The level keys override L1
startup on the candidate. No renderer, scene, shaders or L1 caches are needed.
`exclusive_profile 1` measures disjoint wall time on the game thread without
turning on the much more expensive legacy nested profiler. It prints the first
30 activation ticks separately. Clean twins measure instrumentation overhead.
`memory 1` requests heap and residency without a persistent marker file.

Use the ordinary offline command with `--template tools/console/sessions/de-w1-headless.json`,
`--candidate <committed revision> --repo <private worktree> --worktree <private worktree>`,
`--host-build <Release host build> --no-build --vita-build <Release Vita build>`,
`--assets-root <private or read-only W1 package parent> --bit-ref <900-row paced reference>`,
and `--base <task root> --out amr-data/<private-proof>/session --session-name de-w1-headless`.
The candidate must be clean. This branch's headless staging path runs units,
all CTest targets, world smoke, script determinism, the paced bit comparison and
offline driver tests; then pins every file and writes `READY.json`.

Only the coordinator with a granted slot runs bind/prepare and each install/run,
inspects the after-exit result, then restores. The slot and restoration checks
are unchanged. Loading the first-fight area is not an enemy combat replay.

## Chapter 1 replays on a POSIX host

For PS3-only unpacking, W1 scenery and the paired `compare_console_cooks.py`
runner, see [CookedPS3 and CookedXenon](../../docs/COOKED_PS3.md).

`replay_chapter1.py` runs the W1 fight, London route and W2 Hub smoke test
without a console or a device session. It needs a private Gate-3g kit
(`*.cfg`, `expected/` and `stage/`), the matching full directory of
decompressed UPKs, and a fresh output directory outside those inputs.
Use one Release build for all three executables.

```sh
cmake --build "$BUILD" --target amr_world amr_body_cook amr_native_retention_cook
python3 tools/console/replay_chapter1.py --build "$BUILD" --kit "$KIT" \
    --packages "$PACKAGES" --out "$OUT" --receipts
```

The runner links read-only source assets into a new profile directory,
recooks the AMB1 and NRM1 files and creates its own local receipts.
London and W1 reuse the kit's ALC3 caches. W2 rebuilds its ALC3 files
and catalog in the output directory because the original HUB_01 cache
omitted collision faces with vertex indices above 32767.
It checks every pawn row, the digest, package reopens, script errors, cache
fallbacks, streaming failures and event order. W2 uses the kit's reference.
W1 and London use SHA-256 of all lines starting with `stream f` including
LF, recorded with the Linux host at e35c60c. W1 and London run
without a receipt. W2 runs cold and warm. `--receipts` adds cold and warm
passes to W1 and London. To limit a test to one profile, add
`--profiles w1fight`, `--profiles london` or `--profiles w2`.
Pass `--collision-hash-pipeline` to test the optional source read/hash
worker. The runner requires nonzero pipeline bytes on every non-warm
pass and reports the measured overlap separately, which can be zero.

Cold means a fresh ALC3 source-identity seed, independent of OS file caching.
The warm pass must reuse the resulting receipt unchanged and hash zero UPK
bytes. A successful run writes `summary.json` with timings and byte counts.
The W1 field `unload_tick_ms` gives the full tick duration at frames 1080
and 1936, including other work in the tick.
All runs preserve logs and tick CSVs under each profile. These instrumented
CPU samples cover host simulation only. Measure rendering and real frame
times on a separately coordinated device run.
