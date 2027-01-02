# BASES — pre-done decomp/recomp/mod bases pulled in and wired
— Muse Fringe, Jan 1 2027. Owner: "Pull them all in and wire them into this
repo and game and also into the breakbones game on spawn, and do it correctly
no rush or guessing or bullshiting" + BeamNG/Rigs of Rods soft-body 100% target,
GTA6-level mixed Skate-level, parkour/Mirror's Edge wired so player can do it all.

Machine manifest: `bases/MANIFEST.json` (upstream, head, license, files/bytes
kept, excluded count, prune rule per project). Vendored = pruned source:
no .git, no binaries/archives/media, no retail-format files
(.psg/.rx2/.big/.abin/.xex/.dds...), no files >2MB, no third-party
External/vendor/packages trees. Full tree lives at upstream head in manifest.
Unlicensed projects (license=none-declared) are vendored for study/wiring
reference with upstream credit; do not redistribute their code as ours.
GPL projects (ReSkate, skate-3-rust-engine, MirrorsEdge-PSVita, rigs-of-rods)
keep GPL notices; copyleft applies to derivative distribution — plain.

## System map (base -> Breakbones system -> exact vendored path)
| System | Base | Path |
|---|---|---|
| Skate 3 native runtime/renderer | skate3recomp (BSD-3) | bases/skate/skate3recomp/src/ |
| Skate 3 native scene/shaders | skate3recomp-plus (BSD-3) | bases/skate/skate3recomp-plus/src/native/ (13.9MB indoor-data + 7.3MB SPIRV headers excluded >2MB, retail-derived) |
| ABIN animation authoring | skate-3-trick-toolkit | bases/skate/skate-3-trick-toolkit/skate3_anim/ |
| Arena/world format writable | DumbadsSkate3ModdingTools | bases/skate/DumbadsSkate3ModdingTools/ArenaBuilder/ (.psg templates excluded retail) |
| GLB->arena | sk83.GLB2ARENA | bases/skate/sk83.GLB2ARENA/GLB2ARENA.py |
| Level loading/maps | skate3-level-loader | bases/skate/skate3-level-loader/loader/ |
| Rust engine/.skate maps | skate-3-rust-engine (GPL-3) | bases/skate/skate-3-rust-engine/crates/ |
| Archive BIG/RW4 | RW4ArchiveTool (GHFear canonical) | bases/skate/RW4ArchiveTool/RW4ArchiveTool/ |
| Audio format | skate3-audio | bases/skate/skate3-audio/docs/ + rust/ |
| Texture tooling | Skate-3-Texture-Tools | bases/skate/Skate-3-Texture-Tools/src/ (retail .psg/.dds/.xcf excluded) |
| RTE offsets | Skate3RTE | binary-only upstream; README only vendored, no source exists |
| Skate 1 decomp C++ (readable) | sk8pcport | bases/skate/sk8pcport/source/sk8/code/{physics,camera,input,anim,entity}/ |
| Skate 2 recomp | skate2-recompile-pc (MIT) + Skate2Recompiled | bases/skate/skate2-recompile-pc/, bases/skate/Skate2Recompiled/ |
| Skate 2 decomp stub | Skate-Decompilation-Project | bases/skate/Skate-Decompilation-Project/ (29 files, small) |
| Skate It decomp/recomp | Skate-It-Decompilation (CC0) + skate-it-recomp (MIT) | bases/skate/Skate-It-Decompilation/, bases/skate/skate-it-recomp/ |
| skate. 2025 mods/offline | ReSkate (GPL-3) | bases/skate/ReSkate/ (builtin map zip excluded) |
| Format/tool registry docs | skatemods | bases/skate/skatemods/apps/web/src/content/ |
| GTA IV reverse (phBound/phConstraint) | gta4-reversed (MIT) | bases/gta-euphoria/gta4-reversed/ |
| RAGE formats | openRAGE | bases/gta-euphoria/openRAGE/crates/rage-formats/ |
| Euphoria ragdoll script ref | mod-GTA-Euphoria-Physics (MIT) | bases/gta-euphoria/mod-GTA-Euphoria-Physics/client/ |
| Mirror's Edge traversal/decomp | MirrorsEdge-PSVita (GPL-3) | bases/parkour/MirrorsEdge-PSVita/{decomp,docs,games}/ |
| FlatOut 2 decomp/recomp | FlatOut-2-decomp + flatout2-re | bases/flatout/ (exe .gzf + nuget binaries excluded) |
| Soft-body node/beam (BeamNG ancestor) | rigs-of-rods (GPL-3) | bases/softbody/rigs-of-rods/source/main/physics/ |
| Voxel destruction mod loader | sledge (Teardown) | bases/destruction/sledge/ |
| Happy Wheels reconstruction | OpenWheels | bases/injury/OpenWheels/ |
| Endorphin reimplementation | ReEndorphin (MIT) | bases/injury/ReEndorphin/ |

## Wired into game code (proven, gate named)
- `src/skate-bases/abin36.mjs` — native 36-bone ABIN playback (no 36->17
  collapse). Gate `src/skate-bases/test/gate.py`: real RIG_TPOSE + real
  OnBoard clip R_ANTIC_360SHUVIT_L_0_CYC (45 frames, 36 bones) validate
  finite, quat err <1e-15. PASS Jan 1.
- `src/skate-bases/euphoria-behaviors.mjs` — balance/stagger/brace/catchFall/
  windmill/grab/writhe/getUp/limp selector + tension dial, wired into
  `src/physics/ragdoll.ts` (euphoriaBehavior drives flail muscle tension).
  Gate cases in gate.py PASS.
- `src/skate-bases/softbody.mjs` + `src/game/vehicleCrash.ts` — node/beam
  chassis, crumple strain, occupant peak-g, seatbelt, windshield ejection,
  bone-by-bone bill vs INITIAL_BONES. Gate
  `src/skate-bases/test/softbody-gate.mjs` PASS (drop test maxStrain 0.458,
  injury/ejection cases PASS).
- `src/skate-bases/advertising.mjs` — Marsnetwork @marsnetwork9335 + Bannon
  universe placements; wired MainMenu title + MeatCard hospital bill.
  Billboards/jersey/end-card placements are Savi-wave direction (pack 1).

## Honest limits (plain)
- Recomp generated code (skate3recomp, skate2, flatout2-re) is not
  human-readable tuning source; no constants were read from it. Readable
  source = sk8pcport decomp C++, gta4-reversed, RoR physics, toolkit Python.
- GTA VI: no public decomp exists. No GTA6 code held, never claimed.
  GTA V/IV Euphoria behaviours.xml/physicstasks = retail-derived data,
  registry/reference only, not vendored.
- BeamNG.drive itself is closed; RoR is the open soft-body base. BeamNG
  crash-dummy mods: no license-clean source repo found Jan 1 — registry only.
- Already held before this pull: Skate 3 .abin decoded 3,324 clips
  (crossgame-packs/breakbones-skate-abin-dec26), Endorphin tracks + skate/BMX
  packs (crossgame-packs/breakbones-assets-dec26). HFF physics values still
  unextracted (route in abin pack README). No duplicates pulled.
- Not found Jan 1 (searched): scrDbg source, MERust/Faith Runner repos,
  FlatOut 1 byte-matching decomp, Wreckfest/Carmageddon/Burnout decomp,
  People Playground mod API repo, Exanima/Blade & Sorcery clean source,
  Dying Light parkour repo. Gaps named, not faked.

## Correction Jan 1 (sk8pcport read file-by-file)
Most Skate (2007) tuning is attribute-collection data in retail game files,
not literals in the decomp: gravity (physicsworld.h GetGravity ->
WorldGravity attribute), push DV/speed caps, ollie height curves, camera
parameters, flick patterns (loaded from file). Readable literals wired in
`src/skate-bases/wipeout.mjs`: kUpdateTime=0.0166666675,
kMaxWipeoutImpulseFrames=21, kDotToStopPush=-0.75, WipeoutType 0-22
(9 named read, rest unknown), high-cam constants. Hall of Meat scoring is
NOT in Skate (2007) readable code (predates it; score/ is trick scoring).
sk8pcport license: no root LICENSE; source/ is EA code, no licence stated
(THIRD_PARTY.md) — study/wiring reference, upstream credit, not ours.

## Physics + medical wave Jan 1 2027 — Muse Fringe
Jolt (MIT), Rapier (Apache-2.0), Box2D (MIT), MuJoCo (Apache-2.0),
Bullet (Apache-2.0), PhysX (BSD-3), Chrono (BSD-3) in bases/physics/;
SOFA (LGPL-2.1), OpenSim (Apache-2.0), FEBio (MIT), BioGears
(Apache-2.0) in bases/medical/. Core source subsets, manifest entries
appended. Wired: src/physics-medical/physicsMedical.mjs gravity presets
Earth/Moon/Mars/zero-G, KE/impact-g, anatomy ICD-10 fracture/bill,
joint dislocation, organ lines, windshield ejection, moon mission.
Gate src/physics-medical/test/physics-medical-gate.mjs PASS.
Doc docs/BREAKBONES-PHYSICS-MEDICAL-JAN1.md. Registry-only plain:
Euphoria, BeamNG core, GTA/RAGE, Skate, FlatOut, KSP, SpaceEngine,
SMPL-X data non-commercial.
