# Alt-sources catalogue + lanes/arcade verdicts — 2026-12-15

Plain words first: the old repo `mhvnsnt/Bannon` (101.7 GB, over quota,
read-only archive, issue #718) holds three big raw pools the shipped game
does not load. This lane catalogued all three file by file through the
GitHub API tree listings (no full clone, nothing pushed to the old repo),
ranked what to convert first, and landed one pilot batch (section 5).
Only file-given names are used; unknown stays unknown.

Method: recursive GitHub git-tree listings of `alt-sources/`
(tree 7ee58aa7), `lanes/` (4c899633) and `arcade/` (d588755b) on old
Bannon main, summed by path, size and extension, with duplicate blob-SHA
checks across the three trees. Sizes below are exact byte sums from the
tree listings. `.partNNN` files are 99,000,000-byte pieces of a larger
original (see `alt-sources/README.md` in the old repo: concatenating the
pieces in order rebuilds the original byte-for-byte, verified against
`MANIFEST.tsv` / `PIECES.sha256`).

## 1. Totals

| Tree | Files | Bytes | GB | Loaded by shipped game? |
|---|---:|---:|---:|---|
| `alt-sources/` | 32,576 | 27,517,173,448 | 27.52 | No, 0 references |
| `lanes/` | 210 | 6,132,683,940 | 6.13 | No, 0 references |
| `arcade/` | 25,039 | 5,803,241,920 | 5.80 | No (about 2 references, Dec 13) |
| **Total catalogued** | **57,825** | **39,453,099,308** | **39.45** | |

Duplicate check: across the three trees the only cross-tree duplicate
blobs are `reassemble.py` and `reassemble.sh` (the same piece-rebuild
scripts in `alt-sources/` and `lanes/mod-content-hunt/downloads/`).
Inside each tree there are duplicate copies: alt-sources 1,492 duplicate
blob groups / 3,208 extra copies / 817,463,405 wasted bytes; lanes 23
groups / 47 extra / 45,527,808 bytes; arcade 1,303 groups / 2,146 extra /
405,165,585 bytes. Nothing is deleted (old repo is read-only); the
duplicates are noted so conversion lanes do not convert the same bytes
twice.

## 2. Alt-sources by source game

| Source folder | Files | GB | Main formats (files / MB) | Converted or raw | Bannon system it feeds | Rank |
|---|---:|---:|---|---|---|---:|
| `overgrowth/` | 83 | 8.149 | `.partNNN` 83 / 8,149 (one split zip, `Overgrowth.v1.4.0.zip`) | Raw, still one archive | Physics / animation (combat movement) | 8 |
| `wwe2k22/` | 11,931 | 5.701 | `.mdl` 1,714 / 3,575, `.tex` 2,456 / 1,024, `.anims` 413 / 815, `.ycl` 106 / 66, `.hair_ywa` 89 / 39, `.json` listings 3 / 38, `.inst` 500 / 25, `.jsfb` 1,354 / 25 | Extracted but unconverted (2K22 native formats) | Bodies, arenas, belts, animation, hair | 3 |
| `firepro/` | 7,808 | 5.064 | `.partNNN` 40 / 3,838, no-extension 7,566 / 1,086, `.resS` 17 / 58, `.dll` 34 / 30, `.assets` 62 / 14 | Raw Unity install (`Fire.Pro.Wrestling.World.v2.15.2`) | Moves, roster data, theme music, edit parts | 6 |
| `wwe2k19/` | 1,102 | 2.743 | `.pac` 1,019 / 2,257, `.bk2` 81 / 486 | Extracted subset, unconverted | Arenas, entrance, menu, movies | 4 |
| `human-fall-flat/` | 45 | 2.280 | `.partNNN` 24 / 2,280 (split `.rar`) + `partial/` 21 small files | Raw archive, not extracted | Physics (grabbing, ragdoll) | 7 |
| `gang-beasts/` | 204 | 1.313 | `.bundle` 99 / 794, `.partNNN` 6 / 365, `.dll` 16 / 110, `.resS` 3 / 17 | Raw Unity install (`Gang.Beasts.v1.27`) | Physics (soft-body grappling), stages | 7 |
| `trauma/` | 218 | 1.237 | `.partNNN` 11 / 827, `.resS` 17 / 197, `.resource` 5 / 88, `.dll` 133 / 67, `.assets` 13 / 40 | Raw Unity install (`Trauma Pro Wrestling_Data`) | Moves, bodies, arenas (wrestling-native) | 5 |
| `wrestling-empire/` | 319 | 0.429 | `.partNNN` 2 / 164, `.dll` 159 / 85, no-extension 35 / 69, `.resS` 28 / 49, `.assets` 27 / 47, `.pdf` 3 / 4 | Raw Unity install (`Wrestling.Empire.v1.77`) | Career/match logic data, moves, bodies | 2 |
| `toribash/` | 6,609 | 0.397 | `.tga` 4,662 / 205, `.rpl` 109 / 84, `.tbm` 1,274 / 29, `.ogg` 1 / 27, `.wav` 82 / 8, `.obj` 27 / 4, `.lua` 111 / 3 | Partly open formats already (`.wav`, `.obj`, `.lua`, `.tbm` text) | Physics audio, props, mod/rule data | 1 (audio/props) |
| `red-faction-guerrilla/` | 4,252 | 0.199 | `.vpp_pc` 9 / 68, `.xtbl` 846 / 44, `.rfgzone_pc` 204 / 19, `.str2_pc` 452 / 14, `.anim_pc` 2,582 / 12 | Extracted; `.xtbl` tables are readable data | Destruction/physics tables, animation list | 9 |
| root files | 5 | 0.005 | `MANIFEST.tsv` 4,856,665 B, `PIECES.sha256`, `README.md`, `reassemble.py`, `reassemble.sh` | Index + rebuild scripts | Backup/conversion tooling | — |

No Tekken, GTA or FiveM material is inside `alt-sources/` itself: the
old README lists `tekken7/` and others as empty placeholder directories
that were never landed. Those sources live elsewhere (2K26 raw, mod
downloads in `lanes/`, other repos) and are not double-counted here.

### Per-source detail and next step

- **toribash/** (`Toribash-5.76`): the only source with open-format
  material ready to wire today: 82 `.wav` impact/pain/grip sounds
  (7,869,738 B, file-given names like `body_hit1.wav`,
  `body_impact_hard1.wav`, `grip.wav`), 27 `.obj` props (3,832,195 B),
  111 `.lua` scripts, 1,274 `.tbm` mod files. 917 extra duplicate copies
  inside the tree, so dedupe by blob SHA before landing. Next: land the
  `.wav` set into `assets/audio/toribash/` with a registry entry, convert
  `.obj` props to GLB with Blender/`gltfpack`. Feeds physics audio +
  props. Small, do first.
- **wrestling-empire/** (`Wrestling.Empire.v1.77`): full Unity install,
  biggest piece `resources.assets.resS` split in 2 parts (164 MB).
  Nothing converted. Next: reassemble pieces, extract with AssetRipper
  (top-level Unity extractor) to meshes/textures/animation, and pull the
  data tables for career/match logic. Bannon already holds MDickie move
  JSON (`assets/moves/mdickie_*.json`, `assets/data/we/moves.json`), so
  this fills bodies/arenas/logic, not moves from zero.
- **wwe2k22/** (`bf00` 4.089 GB / 7,679 files, `bf01` 1.226 GB / 3,659,
  `bf02` 0.347 GB / 582, plus listing JSONs): already extracted to native
  files. Biggest subtrees: `bf00/Arena/Commonness` 1.110 GB,
  `bf00/Arena/Main` 0.987 GB, `bf00/Arena/Stadium` 0.769 GB,
  `bf00/Animation/Acts` 0.637 GB, `bf00/Animation/animbanks` 0.178 GB,
  then per-belt and per-character folders (e.g.
  `bf00/Characters/816_Rhea_Ripley_2019`). 1,644 extra duplicate copies.
  Next: `.mdl`+`.tex` to GLB with the same 2K conversion route the 2K19/
  2K26 lanes use (CakeView/2K modding tools + Blender), `.anims` to baked
  clips, arena folders first because arena/show is a board system.
- **wwe2k19/** (`essential/Modding Militia - WWE 2K19 Essential Pack`):
  `pac/arena` 1.221 GB / 163 files, `movies/fullscreen` 0.486 GB / 81
  `.bk2`, `pac/menu` 0.381 GB, unpacked arena graphics `pac` 0.380 GB,
  `pac/mov` 0.259 GB. Note the 2K19 reference batches already landed in
  Bannon-game (arena/props/ch GLBs, Dec 15) came from the old repo's
  reference subsets, not from this tree; this tree is the raw `.pac`
  source behind them. Next: `.pac` extraction (Pac Editor / WrestleMinus
  class tools) only for arena/menu pieces not already converted; `.bk2`
  movies to web video with FFmpeg (`bink` decoder) for entrance/trons.
- **trauma/** (`game/Trauma Pro Wrestling_Data`): Unity wrestling game,
  `sharedassets1.assets.resS` split in 3+ pieces. Next: AssetRipper
  extraction like Wrestling Empire; wrestling-native moves/bodies make it
  worth more per byte than its size suggests.
- **firepro/** (`Fire.Pro.Wrestling.World.v2.15.2`): Unity install;
  `resources.assets` split into 40 pieces (3.838 GB), `dlc_assets/
  njpw_story1` 0.821 GB / 2,345 files, `dlc_assets/theme_music` 0.163 GB.
  Next: AssetRipper for edit parts/sprites/theme music; move/roster data
  for the moveset system. Big and 2D-sprite based, so after the 3D
  wrestling sources.
- **gang-beasts/** + **human-fall-flat/**: physics sources. Gang Beasts
  is an extracted Unity install (`.bundle` 99 files); Human Fall Flat is
  still a split `.rar` (24 pieces) with only a 21-file `partial/`. Next:
  extract Human Fall Flat archive (7-Zip) first, then AssetRipper both;
  the value is grab/ragdoll physics behaviour and stage props, not
  bodies. This is the same physics direction as the M-Endorphin work;
  coordinate so the extraction is done once.
- **overgrowth/**: one split zip, 83 pieces, 8.149 GB, nothing extracted.
  Bannon-game already holds Overgrowth open-source animation code landed
  Dec 15 (`top-rope` lane, commit 6f875d5), so this archive is the
  retail-data counterpart. Next: reassemble + 7-Zip extract, then
  inventory against what the top-rope lane already mined before
  converting anything. Biggest single item, lowest urgency.
- **red-faction-guerrilla/** (`extracted/`): 846 `.xtbl` tables (44 MB)
  are readable XML-style data; `misc_xtbl/` and `table/` hold duplicate
  copies of the same tables (488 extra duplicate copies in this source).
  Next: parse the unique `.xtbl` set (gameplay/destruction properties)
  into JSON for the physics/destruction system; `.anim_pc` (2,582 files,
  12 MB) and `.vpp_pc` packs after that with RFG modding tools
  (Gibbed's tools class).

## 3. Lanes verdict (`lanes/mod-content-hunt/downloads/`, 210 files, 6.133 GB)

All of `lanes/` is one download hunt: ProWrestlingMods-style 2K26 mod
packs, still packed (53 `.partNNN` pieces = 4.802 GB, 25 `.zip`,
9 `.rar`, 1 `.7z`), plus a small unpacked set. Nothing converted, 0 game
references. Verdict per folder:

| Folder | Files | GB | Verdict |
|---|---:|---:|---|
| `pwm_arenas` | 30 | 2.576 | **Wire** — 2K26 arena/show packs (file-given names incl. `wrestlemania-42-2k26.zip`, `the-colosseum-2k26.zip`, `gm_construct_2k26.zip`, JCW Lunacy arena split pack). Unpack, convert arena parts to GLB, register per show preset. |
| `pwm_moves` | 29 | 2.419 | **Wire** — entrance/move animation packs (`unlocked-moves-plus-1.2.zip`, `dexters-move-pack-2k26.zip`, entrance ports). Unpack, bake to clips, register in clips registry. |
| `pwm_gfx` | 5 | 0.373 | **Wire** — show GFX packs (TNA iMPACT '06 and '26). Convert to tron/menu textures. |
| `pwm_champs` | 74 | 0.341 | **Wire** — championship belts; part already unpacked (`.mcd` 15 files / 55 MB, `.dds` textures, `.hkt`), part packed (`.rar`/`.zip`). Convert `.mcd`+`.dds` to GLB belts. |
| `pwm_tools` | 11 | 0.218 | **Archive as tools** — modding tools (`WWE2K_Backporter.exe`, `gfx-converter-tools-2k25.rar`, `ToFromDDS.zip`, injector/lab packs). Not game material; keep as the conversion toolbox, do not wire. |
| `pwm_weapons` | 46 | 0.193 | **Wire** — weapon/prop packs plus unpacked chair textures (`.dds` variants). Convert to GLB props. |
| `pwm_matches` | 3 | 0.012 | **Wire** — match-type packs (Punjabi Prison, Ultimate X, light-tube propset). Small; convert with arenas. |
| `genesis` | 2 | 0.001 | **Archive** — `Genesis User Guide.pdf` + README, documentation only. |
| root manifests/logs | 10 | 0.000 | **Archive** — `MANIFEST.tsv`, `PIECES.sha256`, reassemble scripts, download logs. Backup index (see backup plan). |

Duplicate-of-what: none of `lanes/` duplicates `alt-sources/` or
`arcade/` by blob SHA (only the reassemble scripts). Whether individual
packs duplicate material already converted into Bannon-game assets can
only be settled after unpacking; check names against `assets/models`,
`assets/reference` and the belt/arena registries at conversion time.

## 4. Arcade verdict (`arcade/`, 25,039 files, 5.803 GB)

`arcade/` is two different things sharing a folder:

| Part | Files | GB | Verdict |
|---|---:|---:|---|
| `moveset/data/converted/koc2-phases` | 8,797 | 1.762 | **Wire** — converted move clips (JSON `{dur, keys[{t, pose}]}`) |
| `moveset/data/converted/koc2` | 5,090 | 1.184 | **Wire** — same, base set |
| `moveset/data/converted/koc2-chained` | 5,090 | 1.141 | **Wire, check overlap** — same file count as `koc2`; chained variants, dedupe against `koc2` by name/SHA at landing |
| `moveset/data/converted/vpw2` | 990 | 0.031 | **Wire — pilot landed from here (section 5)** |
| `moveset/data/previews` | 4,831 | 1.433 | **Archive / tooling** — preview renders of the same moves (`nm-deploy` 1,175 files + per-move preview JSON); useful for move identification, not shipped in game |
| `emulatorjs/` | 158 | 0.245 | **Archive as separate product** — EmulatorJS cores (`data/cores` 147 files); the tribute arcade player, not Bannon game material |
| `play*`, `index.html`, `games.json`, `covers/`, `guides/`, `cheats/`, `research/ps2`, `tools/` | 83 | 0.008 | **Archive as separate product** — arcade site pages, cheat files (file-given names incl. `Tekken 3 (USA) (GameShark).cht`), PS2 research. Scope call already recorded on the board; nothing here wires into the wrestling game except the moveset clips above |

Key fact: the converted koc2/vpw2 clips are **not** in the shipped game.
`assets/moves/clips_available.json` in Bannon-game (2,268 names at
3753f47) contains 139 `AKI_*` clips and zero `VPW2_*` / `KOC2_*` names.
The clip format already matches the shipped loader exactly
(`assets/moves/clips/<KEY>.json.jgz`, gunzip, JSON with `dur` and
`keys`), so wiring is gzip + registry, no format conversion. Full
converted set is 19,967 files / 4.118 GB raw JSON; gzipped at the pilot
ratio (479,848 B → 139,658 B, 29%) the whole set lands at roughly
1.2 GB, so land it in batches by game (vpw2 first, then koc2, then
koc2-phases, chained last after dedupe), not one blind copy.

## 5. Pilot landed this lane

8 paired vpw2 moves (P1+P2, 16 clips) from
`arcade/moveset/data/converted/vpw2/`, gzipped byte-exact (source JSON
unchanged inside the gzip) into `assets/moves/clips/` under uppercase
file-given keys, and registered in `assets/moves/clips_available.json`
(`names` and `keys`, count 2,268 → 2,284) so the shipped loader's
phantom filter (`clipExists`) accepts them and `__clipJsonFetch` can
fetch `assets/moves/clips/<KEY>.json.jgz`:

| Key | Source bytes | .jgz bytes | dur | keys |
|---|---:|---:|---:|---:|
| VPW2_ACE_CRUSHER__P1 | 36,200 | 10,752 | 0.6333 | 38 |
| VPW2_ACE_CRUSHER__P2 | 31,707 | 9,321 | 0.5500 | 33 |
| VPW2_BODYSLAM__P1 | 26,972 | 8,100 | 0.4667 | 28 |
| VPW2_BODYSLAM__P2 | 27,169 | 8,163 | 0.4667 | 28 |
| VPW2_CHEST_CHOP__P1 | 19,480 | 5,925 | 0.3333 | 20 |
| VPW2_CHEST_CHOP__P2 | 22,401 | 6,699 | 0.3833 | 23 |
| VPW2_CRADLE_PILEDRIVER__P1 | 54,874 | 14,964 | 0.9667 | 58 |
| VPW2_CRADLE_PILEDRIVER__P2 | 56,048 | 15,672 | 0.9833 | 59 |
| VPW2_DANGEROUS_GERMAN_SUPLEX__P1 | 29,882 | 8,956 | 0.5167 | 31 |
| VPW2_DANGEROUS_GERMAN_SUPLEX__P2 | 28,287 | 8,314 | 0.4833 | 29 |
| VPW2_ARM_THROW__P1 | 18,561 | 5,897 | 0.3167 | 19 |
| VPW2_ARM_THROW__P2 | 16,798 | 5,299 | 0.2833 | 17 |
| VPW2_BOW_AND_ARROW_HOLD__P1 | 43,835 | 12,633 | 0.7667 | 46 |
| VPW2_BOW_AND_ARROW_HOLD__P2 | 43,639 | 11,303 | 0.7667 | 46 |
| VPW2_CORNER_LARIAT_RUSH__P1 | 11,892 | 3,919 | 0.2000 | 12 |
| VPW2_CORNER_LARIAT_RUSH__P2 | 12,103 | 3,741 | 0.2000 | 12 |
| **Total** | **479,848** | **139,658** | | |

Proof done: every source blob fetched by SHA from the old repo and
size-checked; every `.jgz` gunzipped back and parsed with the loader's
exact acceptance check (`j.keys` non-empty), 26 pose joints per key
(pelvis, spineLow, spineMid, chest, neck, head, shL/R, elL/R, haL/R,
hipL/R, knL/R, ftL/R, wrL/R, fiL/R, ankL/R, toL/R — a superset of the
18 joints in shipped AKI clips). Not done: in-browser boot/play proof
and equipping these keys in roster movesets; percentages do not move
until that proof exists. Next batch: remaining 974 vpw2 files
(629 move bases, 361 paired), then koc2.

## 6. Ranked conversion order (all three trees)

1. **Arcade vpw2 rest + koc2 + koc2-phases clips** (converted already;
   gzip + registry batches). Tool: gzip only.
2. **Toribash `.wav` + `.obj`** (open formats). Tools: registry landing;
   Blender → GLB.
3. **Lanes `pwm_champs` unpacked belts + `pwm_weapons` props** (partly
   unpacked). Tools: 7-Zip, `.mcd`/`.dds` → GLB via 2K tools + Blender,
   DDS → PNG via `texconv`/ImageMagick.
4. **Wrestling Empire** extraction (career/logic + bodies). Tool:
   AssetRipper.
5. **WWE 2K22 arenas, then characters/belts, then `.anims`** (extracted
   native). Tools: 2K modding conversion route (CakeView class) +
   Blender; `.tex` → PNG.
6. **WWE 2K19 `.pac` remainder + `.bk2` movies**. Tools: Pac
   Editor/WrestleMinus class; FFmpeg bink decode.
7. **Lanes `pwm_arenas` / `pwm_moves` / `pwm_gfx` / `pwm_matches`**
   (packed 2K26 mod packs; reassemble pieces first). Tools: 7-Zip,
   then same 2K26 conversion as the arena lane.
8. **TRAUMA** extraction. Tool: AssetRipper.
9. **Fire Pro** extraction (edit parts, theme music, move data). Tool:
   AssetRipper.
10. **Gang Beasts + Human Fall Flat** physics extraction (coordinate
    with M-Endorphin lane). Tools: 7-Zip, AssetRipper.
11. **Red Faction `.xtbl` tables** to JSON (destruction/physics data).
    Tool: XML parser; Gibbed-class tools for `.vpp_pc`.
12. **Overgrowth archive** extract + inventory against top-rope lane's
    already-landed Overgrowth code. Tool: 7-Zip.

Every batch lands with a registry entry and a manifest (source path,
source blob SHA, bytes) like the pilot, and board percentages move only
on load/play proof.
