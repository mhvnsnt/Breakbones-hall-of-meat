# Release and install (Mirror's Edge)

`tools/deploy/release.py CONFIG COMMIT` builds a console release:

1. `git archive` of the commit; a working copy is never used.
   Then comes what needs no build, in seconds: the recipe and its paths, lineage, switches, the table of needs, and each gate that
   the recipe marks with `"early": true` (the engine register). All of them run, and one red stops the release before the compilers.
2. The build steps, the cook, the pack. The first failure stops the run. The cook is skipped when
   its tools, recipe and inputs are the same and its files are untouched.
   The pack links the test programs again in every run, also when the cook is skipped, and `tests.json` names their
   commit and hashes. The case step runs no other program, and the receipt keeps the file as `tests`.
3. The gates, on the host: every planned test case, cook check, presence check, image check. What must
   run is written before the build, and `tools/gate.py` refuses the receipt when something did not (docs/GATES.md).
   `tools/gates/opened.py` reads from the sources which files the program opens on the card. Each one is in the package, or has
   a line with its reason under `opens` in the game file. The game goes on without such a file, so nothing else would tell:
   the folder `ui/` was on the card of the owner since 19 December and in no package. The gate judges what the install sends:
   until 28 December 2026 `host_only` kept 14 tables here that the program reads, and no release drew a bullet mark.
4. When every gate passes, the receipt records the commit, cook tool hashes, results, manifest
   hash and the size and SHA-256 of each app file in `app_files`.

Stage one VPK in `out` for a packaged build. If the recipe also stages a loose `eboot.bin`, it
must match the executable inside the VPK. Every VPK file goes under `app` at its archive path,
including `shaders/*.gxp`. The installer skips `sce_sys/` because the promoter rewrites
`param.sfo`. The archive stays on the host. The `host_only` and `once` filters apply to data
files only. Recipes that declare a VPK in `makes` must stage it.

`plan`, `install`, `verify` and `adopt` check actual app file sizes and hashes on the console.
`plan` names missing or changed app files. An incremental install sends only those app files,
with the executable last. Rerun `release.py` for old local receipts without `app_files`, then
run `install` to replace the old console receipt. Use the same checkout of the deploy tools for
both commands, including when a streaming trial calls them through a shell wrapper.

`tools/deploy/install.py CONFIG install` sends the difference to the console and refuses files that
the receipt does not describe. It reads back every file it sent. The console keeps
`build.manifest` and `build.receipt`; the receipt is removed first and written last, so a console
without one holds an unfinished install and a second `install` completes it. The game writes the
receipt id at the start of `boot.log`, which ties each log to a commit. `verify` checks that the
console holds the release, for example after another build was measured. `--override REASON`
installs without a receipt and keeps the reason on the console.

### The memory card as a drive of the PC

Wi-Fi is the default. For a large release, `--drive X:` writes to the memory card that the USB mode of VitaShell shows on the PC:

    python tools/deploy/install.py CONFIG plan --drive X: --files-at \\wsl.localhost\NAME
    python tools/deploy/install.py CONFIG install --drive X: --files-at \\wsl.localhost\NAME
    python tools/deploy/install.py CONFIG verify --full --drive X: --files-at \\wsl.localhost\NAME

It runs with the Python of Windows; `--files-at` says where the Linux paths of the configuration begin. The plan, the order, the guard,
the receipt and the way back (the same command with the configuration of the other release) are those of Wi-Fi. What differs:

* Only a removable drive that holds the app of the configuration and its data folder is written.
* Before the first write the saves are copied to `WORK/saves/TIME` and compared, and the free room is checked (200 MB stay free).
* `flight.route` and `flight.watch` are neither sent nor left, because they start the automatic player. `verify` refuses a card with them.
* Each file is flushed and read back without the cache of Windows, so the hash is the one of the card.
* At the end the drive is flushed and ejected. "NOT EJECTED" says what to do by hand. After `install` the drive is gone:
  mount it again for `verify --full`.
* If the cable leaves, the card has no receipt. Run the same command again: it goes on with what is missing.

`--drive FOLDER` does the same on a plain folder, as a rehearsal.

Measured on the console on 25 December 2026 (firmware 3.60, VitaShell 2.02, two mounts):

* Windows shows the card as a removable drive, 0.3 s after SELECT in VitaShell. 21 MB: 10.7 MB/s written, 12.7 MB/s read back.
* The eject works without administrator rights. It takes the USB device off, as "Safely remove" does: the console refuses to eject only
  the medium. After it, CROSS closes the USB window of VitaShell (circle does nothing there), and ux0 is back on the console.
* The vitastream plugin (screen capture) holds the USB port. Its versions up to 2.5 fail to hand it to VitaShell on this console
  (0x80028005); the two mounts used a repaired build. A console without the plugin does not have this question.

Two whole releases went this way the same day: 1,965 MB in 10 min 43 s and 1,531 MB in 10 min 13 s, each file read back.
`verify --full` of 3,791 MB took 9 minutes. After the second install Windows refused the eject once, a file was still in use, and accepted
it 20 s later: the tool now asks for 30 s. VitaShell must mount the memory card, not the card of the games: the check of the
app folder refuses the other one.

`verify --full` reads every file back and compares its hash; it takes about 20 minutes for 3 GB. `adopt`
does the same for a console that was filled by other means, and writes the manifest and the receipt
only when every file matches. It sends no other file.

`tools/deploy/accept.py CONFIG RUNS` is the last gate, for what only the console can measure. RUNS holds one
folder per run, named after its route, `<route>~2` for a second pass:

| File | From |
| --- | --- |
| `boot.log`, `flight.tsv`, `frames.bin` | `accept.py CONFIG RUNS --collect ROUTE`, after each run |
| `film.mkv` | the film of the screen, from before the loading screen; `film.json` is made of it |

Never read the console by hand while the game plays or closes: "Flight window complete" is not the end, and reads in
those seconds once left the console frozen. Start `--collect` when the game has left the screen. A program that writes
`flight.done` as its last file is then asked for the size of that file alone, and read 15 seconds after it. Any other
program is read after 4 minutes. The `collect` of the quick trial holds the same rule and knows the time of the end.

`accept.py CONFIG RUNS --read-card` first asks the console what it holds. The gate then refuses a log or a card of
another release, a route file that the release does not hold, a run that did not finish and a place that was not
reached. It compares with the last accepted release: boot time, memory, missing actors, and at every place of the
route the median and 90th percentile of the game tick (0.5 ms) and the share of frames under 20 FPS (1 point)
(`tools/perf_check.py`); draws without material or texture (`tools/scene_materials_check.py`); the colours of the
film (`tools/film_check.py`, 0.9). `RUNS/expected.tsv` names the films that a run must skip or watch to their end.
`RUNS/signed.tsv` accepts one window over its limit, with a name and a reason. What was not judged is printed as
GREY. An accepted release becomes the next reference. A pull request into main names the accepted receipt.

`tools/replay_compare.py REFERENCE.bin RUN.bin` compares the frame records of one route on two builds: same
position of the player, same draws and same triangles on every frame. For a change that must only make the
game faster, any difference is a regression.

The configuration is a JSON file outside the repository, since it names private paths. The scripts that it runs
are in `tools/deploy/recipes` of the commit that is built:

| Key | Meaning |
| --- | --- |
| `repo`, `work`, `out` | repository, work folder (source, builds, logs, receipt), files to send |
| `game` | the game file inside the repository, such as `games/mirrors-edge.json` |
| `env` | variables for the steps, which also get `SRC`, `WORK`, `OUT`, `COMMIT`, `REPO` and `RECIPE` |
| `external` | list of `{name, path}`: every path outside the work folder that a step reads, given to it as a variable |
| `needs` | `data`, the folder of the private data, and `parent`, the commit that this release goes on top of, and `parent_receipt`, the `receipt.json` of that release; `accepted` is optional, see below |
| `card` | file that says which release is on the card; `install.py` writes it after an install, and the lineage gate reads it |
| `switches` | the `.flag` files that go on the card with this release, `{"name.flag": "word inside, or empty"}` |
| `build`, `gates` | lists of `{name, run}`; `run` is a bash command |
| `cook` | `run`, `tools` (files whose hash decides whether to cook) and `inputs` |
| `makes` | files that the build must make, such as `eboot.bin`; removed before it starts |
| `pack` | bash command that completes `out` |
| `host`, `port`, `data`, `app` | console address and folders |
| `protect` | folders under `data` that must not change, such as `save` |
| `accepted` | folder of the accepted releases and their logs |
| `log_only` | routes that may be a single `<route>.log`, without places, scenery and film |
| `host_only`, `once` | endings that stay on the host, but for the tables that the program reads (`RUNTIME` in `install.py`); patterns sent once when zones of a chapter share a file, from the zone whose copy the loader reads |
| `package`, `base` | name of a package that holds chapters only, and the work folder of the full release that it goes on top of |
| `chapters` | the chapter folders that this release holds, such as `["sp01b", "sp02"]`; only these are cleaned |
| `remove_chapters` | chapter folders to take off the console: their recognized files go, and `plan` prints each one |
| `guard` | command that must succeed before anything is written to the console |

`SCENE_OPTIONS` in `env` gives more options to every scene cook of the package: `--srgb-textures`, and for a chapter that was measured
`--diffuse-budget PLAN` ([texture transfer](engine/format-texture-transfer.md)). A plan names materials of the game: it stays in the
private data, and `cook.inputs` lists it, or a changed plan does not cook again. The presence gate is red when no picture is for the sampler.
The tutorial has its own cook and takes none of this.

The recipe cooks everything that the package holds and copies nothing from an earlier release. `external` names the game
data, the test data and `FILMS`, the folder that `me_cook_films.py` made: the films do not depend on the commit, but
`cook.inputs` lists them. `SCREENS` is the same for the films of televisions and computers (`me_screen_frames.py`): the
recipes of the Flight and of a chapter take the ones that it or `DATA_ROOT/screens` holds and make the others with ffmpeg, before
the first zone. `env.LANGUAGES` holds the languages of the card, the first one first. The game goes on without
its films, menus or pedestrians, so the presence gate runs `complete.py`: whatever a cook of this commit can make and
the package lacks is red, and so is a film or a sound bank without one of the languages.

The same gate runs `signed.py`. Bodies (`.amb`) and collision indices (`alc3.sources`) must match the
[cooked data revision](engine/format-cooked-file-identity.md). An `.alc` file does not name the program, and the game would take one of an older cook, so the last
line of cook.sh notes the hash of each one it made. The package may hold no other.

`needs.accepted` is a list of red items of the table of needs that a person took for ONE release. Each entry is
`{commit, code, item, detail, reason, repair, by, date}`: the full hash of the commit that is released, the reason
code, the item and its text as the gate prints them, why this release may go out with it, where it is repaired, who
said yes and when. The gate prints these items apart as `NAMED accepted-by-name`, never as green, and the receipt
holds them in full as `accepted_by_name`. An entry for another commit, with another text, without one of its fields,
twice, or without its red item is red, and an item that nobody named stays red. Nothing else can be accepted this way:
no case, no image, no other gate.

A name holds for one release and does not pass on. The gate compares with `parent` and does not refuse what was
already there, so it reads `accepted_by_name` in `parent_receipt` and asks each of those items again: it is red until
it is repaired, also when nothing of it changed. A state that fell must be back where it was, over any number of
releases. A release is red (`parent-receipt`, which nobody can accept by name) when that receipt is missing, is not
readable or is of another commit, or when one of its items cannot be found in the parent or asked again. A release
without `parent` is red too (`no-parent`); for the first release of a game a person accepts that by name.

Two limits: an accepted function that loses the address in its comment is no longer asked, as any function without an
address; and the falls of the table that nobody accepted are seen for its last change only.

Two gates compare the package with the card (`tools/gates/lineage.py`). They run before the build, so a mistake costs
seconds, and again on the packed files. `python tools/gates/lineage.py CONFIG.json COMMIT` runs them alone.

- Lineage: each commit of the release on the card that the new commit does not hold, neither itself nor as an equal
  patch, is red (`lineage`). A commit that may stay behind, for example one that another repair replaced, gets a line in
  `tools/gates/accepted-lineage.tsv`: its full hash, a tab, the reason. A patch that a conflict changed on the way is not
  an equal patch, so it needs such a line too. An install over another way than `install.py` must correct the card file.
- Switches: each `.flag` of `switches`, of the pack step and of the packed files must be a name that a source under
  `src/` reads, else it is red (`switch-unknown`). The receipt lists all names that this program reads.

### A package of one chapter

A chapter can go out as a small package of its own, on top of a release that is already built. The release of the first
chapter then never changes because of the second.

- Its game file (`games/mirrors-edge-sp02.json`) says `on_top`, and under `packs` how its level pack is made: the pairs of
  zones that are in memory together, the rows, and the order of play. `tools/deploy/level_pack.py GAME CHAPTER HOST STAGE CHUNKS`
  makes the pack and `--check` reads it again. The Flight uses the same program with the `packs` of its own game file.
- Its configuration has `package` and `base`. `release.py` refuses a base without a green receipt, and one whose commit
  has another program (`src` without `src/host`, `shaders`, `third_party`, `CMakeLists.txt`). A later commit that only changed tools is good.
- `chapter-setup.sh`, `chapter-cook.sh` and `chapter-pack.sh` make it. The zones, voices, sounds and people come from
  `streamed.sh`, which `cook.sh` uses for the Flight too, so there is one way for both.
- A live set (`L0`, `L1`, ...) holds the packages and the collision of zones that play together. It has no scene: the
  picture comes from the pack.
- `chapter.tsv` goes on the card: it is the table of the chapter, and the game and the tools read the same one. The maps give its
  levels and checkpoints. `me_campaign_survey.py --tasks collision` adds a row `asset` for each package that the levels need besides
  the startup ones and a row `volumes` for each level with movement volumes. Without them the game opens no `*.volumes.alc`: no ladder.

Its gates:

| Gate | Red when |
| --- | --- |
| `chapter-presence.sh` | a file that this commit can cook for the chapter is missing: levels, sounds, draw distances, films of screens, rows of `chapter.tsv` for movement volumes and loose packages, marks of shots, weapons, pedestrians |
| `chapter-play.sh` | the automatic player does not reach the last checkpoint, at the speed of the console, without a fault and without a wait for a level |
| `chapter-memory.sh` | the heap of a place, with the real menus open, is over the line that Flight gave on the console |

`install.py` writes `sp02.receipt` and `sp02.manifest` beside the ones of the base. It refuses the package when the card
does not hold the base, and says so when a new base leaves an old chapter package behind.

### Short Flight trials

Run this in WSL on the machine that cooked the installed base. Use the same
compiler, the original unpacked stage and a separate, reusable build directory.
The base needs the timed player (`da314b29`), `ME_AUTO_PLAYER=ON` and a release
receipt with `app_files`. The candidate also needs the trial readers. Keep
the release checkout, stage and configuration intact until restoration.

~~~sh
Q=tools/deploy/quick.sh
W="$HOME/me-quick"
bash "$Q" prepare "$CONFIG" "$COMMIT" "$W" --checkpoint Office --minutes 1 \
    --test route_timed_window --test alc3_trial
~~~

`prepare` stays offline. It verifies the local release receipt, exports the
commit, builds host tools and runs every requested unit-test filter with
`--no-skip`. Add one `--test` for each case or substring. The installed AMB1
revision comes from Core.amb covered by the receipt's manifest. The
[recook check](engine/format-cooked-file-identity.md) must pass before the Vita
build and plan. Changes to other cooked formats need a full release. A
successful comparison is specific to these files and this candidate.

The script prints step times, the changed app files, and the commands for the
console owner. The two runs use the same staged route, or the candidate's
tracked Flight route if the stage has none. Use an intermediate checkpoint
with enough route left for the requested duration. The clock measures
simulated seconds. A complete minute at 30 Hz has 1,800 ticks.

1. In an exclusive window, follow the printed `arm`, launch and `collect`
   commands for the installed base, then the trial. Wait for the game to
   exit each time. The launch command uses the release machine's wave6
   environment. Each device step runs the configured ownership guard.
2. Read the table and keep `$W/runs/<plan id>/{base,trial}`. Each folder has
   the boot log for just that launch, the route table, the binary frame probe
   and the numbers. FPS comes from unpaused frame intervals. Each interval
   strictly over 200,000 microseconds counts once. Wall time includes the
   operator's delay between arming and collecting. A failed or short run is
   labelled separately.
   To compare the switches of one program, arm the trial again with
   `--flag NAME` for each of them, `cores` for `cores.flag`, and collect after
   each launch. The run is named after its switches, `trial+cores`, and a
   repeated run gets a number. The boot log must show their values. The next
   run and the restoration remove them. A switch already on the console is
   refused. A second program over the same base can start with
   `arm "$W" trial --no-base`: the same checks, without a run of the base.
3. Always finish with `bash "$Q" restore "$W"`, including after an interrupted
   transfer. Until then the device has no release receipt. Restoration checks
   the base app, restores the previous route and table, checks protected files
   and writes the original receipt last. Keep the workspace until it succeeds.

The first build creates two build trees. Reuse them for small changes.
The host comparison took 134 seconds against the b2s files in WSL and
100 seconds for a same-host pair on Mac. The 15-minute goal includes both
console runs and needs a measurement on hardware.

### Flight display packs

Build the scene and stream tools under $WORK/host from the exported tree. Include
me_stream_cook and me_stream_pack in cook.tools alongside the scene tools. For the
Flight part of the cook use all nine restores, including E1. Set T to the legacy
input and start with fresh output. Preserve the existing audio and character steps.

    "$WORK/host/me_sp01_cook" "$T" "$OUT" --chapter sp01b --set E0,E1,E2,E3,E4,E5,E6,E7,E8 --shared-textures --only boot,collision,scene

After assembling the stage, finish the pack command with

    python3 "$SRC/tools/deploy/level_pack.py" "$SRC/games/mirrors-edge.json" sp01b "$WORK/host" "$OUT/sp01b" "$WORK/stage/chunks"

This runs the [sublevel cook and overlap recipe](engine/platform-level-residency.md)
in temporary storage and checks the resulting pack before replacing levels.vlp.
For a release containing sp01b/levels.vlp, release.py and install.py both run

    "$WORK/host/me_stream_pack" --check "$OUT/sp01b/levels.vlp" --stage SP01b "$OUT/sp01b" --cap 83886080

This hashes each installed VSC even on a cached cook and under --override. A
failure prevents a new receipt or any upload. Keep the pack and its VSC and VSL
files together in the install.

### Returning to a build with fewer zones

Run `plan` to see each proposed removal. The installer lists the actual chapter
directories because a leftover `sp01b/E1/zone.levels` activates E1 even when
neither manifest mentions it. A stale `alc3.sources` there can disable fast
collision reads for every zone. The boot log names the offending directory.

`install` removes only recognized files absent from the incoming set of shipped
files. It prints each removal and checks the affected directories again before
writing the receipt. The checks cover zone manifests, collision indexes and
receipts, `levels.vlp`, `stream-*.txt`, package stamps and body caches, scenes
and their sidecars, texture packs and generation files, optional cast and
weapon files, and chapter audio banks and manifests. The scan is limited to
the chapters that the configuration names. A chapter of the release that is not
named, or a named one that the release lacks, is refused before anything is
written. Another chapter on the console stays, and `plan` prints it as left
alone. To take it off, name it under `remove_chapters`. The scan leaves directories,
unrecognized files, saves, player files, `*.flag` and `alc3.strict` alone.

`verify`, `adopt` and the base check for a short trial refuse unlisted zone
files by name. Run `install` again to complete an interrupted cleanup.

Run the deployment tests with python tests/tool/test_deploy.py.

# Offline data staging and preflight

This document covers the host-only pack that has to exist before an AMR Vita
run can be treated as a data-complete test. It does not install anything and
does not assert anything about the current remote tree. Receiver/app launch,
deployment restore and any device action remain out of scope.

The tool is `tools/amr_stage_pack.py`; `tools/stage_vita_data.sh` is the
compatibility wrapper. Both create files only. Neither deletes, contacts a
device or writes an automatic installer.

## What the app actually reads

| Vita path | Reader | Dependency shape |
| --- | --- | --- |
| `ux0:data/amr/packages.txt` | `src/vita/main.cpp` (`kListPath`) | one startup package name per line, no `.upk` |
| `ux0:data/amr/packages/*.upk` | `PackageFile::open` through the scenario/streamer | UE3 v690, uncompressed, header tag `0x9E2A83C1` |
| `ux0:data/amr/Coalesced_INT.bin` | `src/core/config.cpp` | Xbox 360 coalesced container, big-endian counts, FStrings |
| `ux0:data/amr/run.cfg` | `src/core/scenario.cpp` | ticks/input/every/dt/start/mode |
| `ux0:data/amr/Chapter1_L1.vsc` | `src/vita/scene_file.cpp` | VSC1 v3 with the bounded binding table |
| `ux0:data/amr/vita-textures/*.vtex` | `src/vita/render.cpp` | VTX1 containers named by the scene texture table |
| `ux0:data/amr/alice/alice.vsk` | `src/vita/alice_file.cpp` | VSK1 body mesh |
| `ux0:data/amr/alice/alice_{idle,run}.van` | `src/vita/game_app.cpp` | VAN1 animations loaded at gameplay startup |
| `ux0:data/amr/alice/alice_{skirt,bow,ribbon}.vsk` | `src/vita/game_app.cpp` | VSK1 outfit meshes |
| `ux0:data/amr/alice/textures/*.vtex` | `src/vita/game_app.cpp` | VTX1 textures named by the VSK1 files |
| `ux0:data/amr/vita-npc/npc.manifest` | `src/vita/npc_file.cpp` | one row per placed skeletal actor (docs/NPC.md) |
| `ux0:data/amr/vita-npc/*.vsk`, `*.van` | `src/vita/game_app.cpp` | VSK1/VAN1 NPC meshes and clips |
| `ux0:data/amr/vita-npc/textures/*.vtex` | `src/vita/render.cpp` | NPC textures named by the VSK1 files |
| `ux0:data/amr/vita-audio/audio-manifest.txt` + `files/*` | `src/core/audio_runtime.cpp` | tab-separated wave rows and their payloads |
| `ux0:app/AMRV00001/shaders/*.gxp` | `src/vita/render.cpp` | five GXP programs; `ux0:data/amr/shaders` is only a fallback |

The staged pack has two destinations because the app reads two roots:

```
<pack-root>/data/amr/...          -> ux0:data/amr/...
<pack-root>/app/shaders/*.gxp     -> ux0:app/AMRV00001/shaders/*.gxp
<pack-root>/manifest.json         host only
<pack-root>/deployment-plan.json  host only, written after preflight passes
```

## Required inventory

Packages, from the startup list in `src/vita/main.cpp`, the 15 checkpoint flags
in `src/core/checkpoint.cpp`, and the `PlayerStart` path:

* 9 startup packages: Core, Engine, GameFramework, IpDrv, GFxUI, Kynapse,
  AliceGame, Chapter1_L1_P, Chapter1_L1_Doctor_Ins.
* 14 additional checkpoint streamed packages, including
  `Chapter1_L1_LSP_Pubs` (the checkpoint save loads it even though no volume
  covers the checkpoint).
* `Chapter1_L1_Doctor_Office` for the legacy `PlayerStart` start.

That is 24 package files. They are the union, not every `.upk` in
`../amr-data/packages`; `--all-packages` opts into the rest explicitly.

Other required inputs, each read through the format the runtime uses:

* the coalesced config from `../amr-data/Coalesced_INT.bin` (falling back to
  the extracted Mac tree), and generated `packages.txt`/`run.cfg`;
* `Chapter1_L1.vsc` VSC1 **version 3** with exactly one binding whose actor is
  `Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.InterpActor_0`, component
  `...InterpActor_0.StaticMeshComponent_1`, level
  `Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel`. A v1/v2 scene is readable
  by the old renderer but has no runtime door binding, so it is not accepted;
* every texture named in the scene's texture table (60 in the current
  conversion, 47 DXT1 + 13 DXT5, 4,530,176 base-level bytes);
* Alice body + idle/run animations + three outfit meshes, plus every texture
  named by those VSK1 files (4 unique textures currently; the unreferenced
  `Noise_Clouds_A.vtex` in the source folder is not copied just because it is
  present);
* every payload row in `audio-manifest.txt` (976 files / 30,836,477 B in the
  current conversion), not the whole source directory;
* the five GXP shaders `tex_v`, `tex_f`, `tex_lit_v`, `tex_lit_f`, `tex_vc_v`
  for the app destination.

`alice_walk.van`, `audio-cues.txt` and `audio-requests.txt` are diagnostic-only:
the first-level game mode does not read them. If they are absent from the
source, the pack records an explicit omission. Preflight rejects that omission
unless `--allow-diagnostic-omissions` is passed, and the resulting status is
`ready-with-diagnostic-omissions`, never plain `ready`.

## Generating the inputs

Data conversions are not owned by this tool. The existing converters write the
paths above:

```
./build/host-ar/amr_meshes --packages ../amr-data/packages \
    --scene ../amr-data/vita-scene-an --textures ../amr-data/vita-textures \
    --alice-textures ../amr-data/vita-skel/textures --no-obj
./build/host-ar/amr_textures --packages ../amr-data/packages \
    --tfc ../mac-run/game/AliceGame/CookedXenon --out ../amr-data/vita-textures
./build/host-ar/amr_skel --packages ../amr-data/packages \
    --vita ../amr-data/vita-skel --textures ../amr-data/vita-textures
./build/host-ar/amr_alice_assets --packages ../amr-data/packages \
    --tfc ../mac-run/game/AliceGame/CookedXenon --skel ../amr-data/vita-skel
./build/host-ar/amr_audio --packages ../amr-data/packages \
    --out ../amr-data/vita-audio --convert --format auto
```

Package extraction uses `tools/amr_unpack.py` and the user's own cooked files;
see `docs/SCENE.md`, `docs/SKELETAL.md`, `docs/AUDIO.md` and `docs/VITA_BUILD.md`
for converter details. Game data stays under `../amr-data/` and is never
committed.

## Stage

Default inputs are relative to this checkout. Explicit paths are accepted.

```
python3 tools/amr_stage_pack.py stage --out build/host-ar/pack
python3 tools/amr_stage_pack.py verify --pack build/host-ar/pack
```

`stage` refuses a non-empty output directory (use a fresh one), copies the
bounded set, writes `manifest.json`, and runs the same preflight in-process. It
writes `deployment-plan.json` only when that preflight passes; a failed stage is
never reported as ready.

Compatibility wrapper:

```
tools/stage_vita_data.sh [destination] [tool options...]
```

The default destination is still `../amr-data/vita-stage/data/amr`, and a
destination ending in `/data/amr` is treated as that data root, so existing
default invocations keep the same `data/amr` layout while the tool adds the
`app/shaders` destination beside it. A custom path that does not end in
`/data/amr` is now a pack root, so its data lands under `<path>/data/amr`; this
is the one migration difference from the old copy-only script. The old script
copied every package; the new default stages the 24 identified packages (use
`--all-packages` to restore the unbounded copy).

## Manifest and preflight checks

`manifest.json` contains:

* source revision (`git` HEAD or explicit `--revision`), revision source and
  tracked-worktree dirty state;
* the configuration block (startup list, checkpoint/legacy level lists,
  persistent map, required VSC version/binding, remote roots) and a SHA256
  `config_id` over that block (excluding `config_id` itself);
* an identity block: package version/licensee/engine/cooker, coalesced
  file/section/key counts, scene version/counts/binding, texture formats and
  base bytes, Alice mesh/animation identities, audio wave/payload counts and
  codecs, shader stages;
* one entry per staged file with pack-relative path, destination, role,
  required/diagnostic flag, source label, size, SHA256 and format record;
* `missing`, `omissions`, `stage_errors`, `pack_id` (over sorted entry
  path+hash).

`verify` recomputes every hash and parses the staged bytes; it does not trust
the manifest's identity records. It fails on:

* missing required packages (including `LSP_Pubs`), config/scene/textures,
  Alice body/animations/outfits/textures, audio manifest/payloads or shaders;
* malformed manifest JSON/schema, duplicate paths, invalid hashes, unknown
  roles, undeclared files, or a plan that uploads the wrong set;
* absolute, `..`, backslash, drive-letter or symlink-escaping paths;
* a scene that is not VSC1 v3, has no binding, or whose actor/component/level
  does not match the configured ids;
* a scene texture table that differs from the staged `scene.texture` set or a
  VSK texture reference without its `.vtex`;
* an audio manifest row whose payload is missing or has a different size, a
  duplicate wave id, or a payload path that escapes the audio directory;
* a `packages.txt` startup list or `run.cfg` start mode that differs from the
  configuration, or a package source id whose basename does not match the
  staged package;
* `--expect-source-revision`/`--expect-config-id` mismatches.

The previous 2026-11-14 console data inventory cannot pass: its package set
omitted `LSP_Pubs`, its `alice/` directory lacked the three outfit meshes, and
there was no `vita-audio` directory. Preflight reports each as a required
missing dependency before any readiness claim.

## Deployment plan

`deployment-plan.json` lists exactly the manifest files, their remote paths,
sizes and hashes; eight required remote directories; six upload batches
(packages, config/scene, textures, alice, audio, shaders); and twelve bounded
readback samples. Its fixed fields are:

```
"remote_state": "unknown"
"asserts_remote_state": false
"device_actions": []
"mkdir": {"assumed": false, "support": "unknown", ...}
```

The current FTP server's `MKD` support is unknown and is never assumed. The
plan is not an installer.

Exact later read-back checklist for the coordinator:

1. `LIST` each of `ux0:/data/amr`, `packages`, `vita-textures`, `alice`,
   `alice/textures`, `vita-audio`, `vita-audio/files` and
   `ux0:/app/AMRV00001/shaders`. Create any missing directory only after
   confirming `MKD` is accepted, then `LIST` it again.
2. Upload exactly the plan files, in the six batches; delete and replace
   nothing else.
3. `LIST` each directory again and compare the remote names and sizes with the
   plan totals. A listing alone is not a content check.
4. `RETR` the twelve `readback_samples`, compute SHA256 locally and compare
   with the plan. This is a sampled check, not verification of all payloads.
   Before calling a newly deployed acceptance candidate fully hash-verified,
   read back every changed runtime file and compare its manifest hash. Record
   the listings, checked file set, hashes, server and time; do not promote twelve
   samples into a claim about all 1,083 files.
5. Keep the plan at `remote_state: unknown` until that receipt exists. A host
   pack cannot declare the remote tree valid.

## Scope and ownership

Host-only: no console, FTP, companion, USB or emulator action is part of this
tool, and this document makes no hardware claim. The app launch/receiver/
restore path is separate. Existing `docs/VITA_BUILD.md` still describes the
older copy-only stage script; this document supersedes its staging section for
data completeness.

## Pack identity and optional cooked collision

Stage always emits `data/amr/pack-id` as required role `config.pack_id`: exactly
64 lowercase SHA256 hex characters plus newline. It is a normal manifest entry,
with size/hash verification, a readback sample and a position at the end of the
plan's ordered file list. The verifier rejects a different marker, an unexpected
role/path, or a plan that does not publish it last. The deployment driver must
verify every changed upload before publishing this marker and must not start the
app while updating the pack. This tool still performs no hardware actions.

`--collision /absolute/amr-data/collision/draft.acc` includes an ACC1 v3 world
as optional role `collision.cooked`, destination `data/amr/collision/world.acc`.
Without the argument stage discovers assets-root/collision/world.acc if present;
absence preserves builder compatibility. Stage first checks embedded source
sizes/SHA256s against the actual copied packages and config, then binds the
cache to the completed pack id and updates only its id/checksum bytes. No source
mismatch can produce a ready cache. Independent verification rechecks all source
SHA256s, the embedded pack id, and both identity carrier file hashes.

The configuration labels the algorithm `sha256-content-entries-v2`. The id hashes
sorted manifest path/NUL/file-SHA256/newline records excluding identity carrier
roles config.pack_id and collision.cooked; including them is self-referential.
This also allows future per-sublevel caches to carry the same content id. Their
own SHA256s remain in the manifest and deployment plan. Rebinding a cache is
allowed only when its full embedded source identities match the staged content.

Trust model: packages under data/amr change exclusively through this verified
staging/deploy flow, which rewrites the marker and cache together. Default
runtime validation checks package existence/size, config SHA256, marker and core
revision, with zero package-body reads. Use host --collision-cache-verify or
run.cfg collision_verify 1 to detect same-size out-of-flow source mutations;
the expensive full source check is off by default. See docs/COLLISION.md.

## Placed skeletal actors (optional)

The orphanage children are `ux0:data/amr/vita-npc/{npc.manifest,*.vsk,*.van,
textures/*.vtex}` from `amr_npc --convert` (docs/NPC.md). The staging tool has
no NPC role yet, so copy a converted `amr-data/vita-npc/` directory there. When
the manifest is absent the game logs `game npc: no manifest at ...` and draws
only Alice and the level.

## London costume data (optional)

The game loop selects the London set from the checkpoint archetype and reads
`ux0:data/amr/alice-london/{alice.vsk,alice_skirt.vsk,alice_bow.vsk,alice_ribbon.vsk,alice_hair.vsk,alice_idle.van,alice_run.van,alice_walk.van}`
with textures in `ux0:data/amr/alice-london/textures/`. The staging tool's
current Alice roles cover only the wonderland set, so copy a converted
`amr-data/vita-skel-london/` directory to that path on the device (or to
`ux0:data/amr/alice/london/`, which the runtime also probes). Without the
directory the game logs `game: London costume missing, falling back to
Wonderland` and continues on the wonderland files.
