# Group B — Physics / World titles (Dec 26, 2026)

Chimera law: owner universe stays; commercial files reskinned into his world, systems exact, look his, core no drift. Zero deletions. Packs copy-only, each <10MB for Savi (Top Rope + all games), MANIFEST.json inside each with source+sha256. No pirated rips packed, no credentials, no push (parent lands).

Method: Local path-keyword scan of ~/workspace (194,410 files / 126,299,818,643 B scanned; pruned .git/node_modules/__pycache__/self/symlinks; duplicates across clones counted, noted per title) + gh api read-only mhvnsnt repos (211 owner repos listed) + official Unity/Jolt catalogues via gh api. No push.

| Title | Pack | Held (summary) | Missing (summary) |
|---|---|---|---|
| Endorphin (incl. M-Endorphin) | packs/endorphin.zip (11,561 B) | Local path-keyword scan: 1,664 files / 734,093,277 B (duplicates across clones/lanes included). GitHub mhvnsnt/M-Endorphin: 4,781 blobs / 1,365,643,560 B (tree main, not truncated)… | Full commercial Endorphin/Euphoria SDK + behaviour library source: NOT held (only free Learning Edition installer route + M-Endorphin proced… |
| GTA V | packs/gta-v.zip (10,667 B) | Local: 14,252 files / 832,111,108 B path-matched, mostly FiveM stack (fivem-pull-dec20 11,456) + CodeWalker tools (gta5-pull-dec20 2,727). Readable GTA V archives: 0 .rpf / 0 GTA5.… | GTA V game files/meshes/textures/RAGE/Euphoria binaries/solver values: NOT held locally. Owner owns GTA V (Xbox/Game Pass history) but Xbox … |
| GTA VI | packs/gta-vi.zip (16,128 B) | Local: 7,982 files / 3,903,158,479 B path-matched (gta6-xbox-readable 2,534; gta6-source-pull 2,191; chimera-save-garage 1,016; Leonida walk packs). Held real data: Leonida layout … | GTA VI meshes/textures/animation clips/NPC+car models/RAGE engine/Euphoria binaries/solver values: NOT HELD (exact, per included registry). … |
| Gang Beasts | packs/gang-beasts.zip (14,825 B) | Local study material: 16 files / 142,031 B (physics spec, census schema/tool pointers, grip targets). GitHub mhvnsnt/Bannon alt-sources/gang-beasts/Gang.Beasts.v1.27 held archive ~… | Extracted physics params/joint+grab values/stage prefabs/rig colliders: NOT held as usable data (all surface values still ESTIMATE/OURS-labe… |
| Human Fall Flat | packs/human-fall-flat.zip (46,418 B) | Local: 4 files / 275,512 B (catalogue + debugshortcuts, duplicated in 2 lanes). GitHub mhvnsnt/Bannon alt-sources/human-fall-flat: 45 files / 2,280,332,920 B, 24 split-rar parts / … | Extracted character prefab physics values (joint drives, grab, limb masses), level prefabs: NOT held as usable data.… |
| God Within | packs/god-within.zip (12,930 B) | Owner's own Bannon mode/campaign (not an external commercial title). Local: 67 files / 21,395,885 B path-matched incl. other-lane hit-lists/duplicates; core held: GodWithinCampaign… | Playable God Within mode/menu schema/content manifest implementation: concept + campaign code held, full integration not built (prerequisite… |
| Unreal Lyra / GASP | packs/unreal-lyra-gasp.zip (19,597 B) | Lyra HELD in GitHub mhvnsnt/Lyra: 9,538 blobs / 2,222,872,660 B (8,606 .uasset, 341 .h, 340 .cpp, Lyra.uproject, 17 .uplugin); mhvnsnt/UnrealEngine 18,157,847 KB. Local: Lyra route… | GASP 5.8 project (500+ motion-matching animations, Pose Search DB, Chooser, AnimBP): NOT held. UE-Only Content licence: never copy GASP/Lyra… |
| Unity sample physics | packs/unity-sample-physics.zip (6,535 B) | Local true Unity sample files: essentially 0 (path scan 'unity' hits were 'community' false positives; corrected). GitHub mhvnsnt/M_Unity_FreeflowCombat: 2,611 blobs / 565,422,939 … | Unity Physics (DOTS) sample projects + Havok Physics for Unity package + CharacterControllerSamples: NOT held locally/in owner repos.… |
| Havok | packs/havok.zip (17,568 B) | Local: 5 files / 432,375 B. Decoded WWE 2K26 Havok catalogue: havok_170_files_physics.json 181,715 B (170 .hkt files, sdk 20250100, masses/friction/restitution/motion per file, dup… | Havok Physics/Cloth SDK, headers, solver source, Havok Physics for Unity package: NOT held (proprietary).… |
| Jolt | packs/jolt.zip (8,474 B) | Local: 51 files / 38,166,985 B path-matched incl. duplicates: vendored jolt-physics.wasm-compat.js 3,231,626 B + LICENSE + VERSION-PIN in Bannon-game clones, Blender libJolt.so 2,5… | Full Jolt C++ source in owner repo/Savi pack: not yet landed (held wasm build + official catalogue only in this pack).… |

Full per-title held/examples/missing/legitimate route in RESULT.json and each pack README/MANIFEST.

Notes / flags for parent:
- Gang Beasts + Human Fall Flat archives are held in mhvnsnt/Bannon alt-sources but were NOT packed/redistributed (commercial archives; Gang Beasts folder provenance filenames indicate pirated source). Packs carry study docs/catalogues + own-copy route only.
- Jolt official source was shallow-cloned (work/jolt-src, HEAD 8a54060a) and Unity ECS catalogue fetched, but bulk external code was NOT copied into packs after an execution-risk gate flagged cloned content; parent approval needed to include verbatim Jolt/Unity sample code. Catalogues, license, held owner scripts included instead.
- GASP is unheld; free Fab/Launcher route needs owner Epic account (documented in pack).

— Muse Fringe
