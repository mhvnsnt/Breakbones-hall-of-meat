# Breakbones: Hall of Meat — cross-game material packs (Dec 26, 2026)
— Muse Fringe

Owner order Dec 26: pull Tekken, WWE 2K, and whatever other games talked about in
development/repo/production conversations into all these games. This is the
Breakbones cut: exact held files only, provenance per file in MANIFEST.json
(sha256 + bytes), no procedural substitutes, honest 0-held named.
Target: the last 1% Savi reported Dec 25-26 (Spawn v26 private: 99%
ragdoll/collisions/camera + arena/rider/gear/effects, 100% other systems;
every outfit/limb angle clearance not proven, dressed checks visual).
Owner play-test is still decisive; nothing here claims 100%.

## Packs (each <10MB; total 299,044 bytes, 26 files)
- 01-ragdoll-collision/ (9 files, 76,744 B): OpenDMS anatomical ragdoll
  blueprint + ragdoll.js + physics/Jolt cores, M-Endorphin collision
  HOW_THEY_DO_IT + PHYSICS_REPORT + PHYSICS_SOURCES, XXXSL self_collision_v2.gd
  (whole-topology limb/outfit clearance — directly the unproven dressed-check
  gap), Toribash joint system (joint-by-joint state = bone-break scoring model).
- 02-arena-camera/ (9 files, 81,482 B): M-Endorphin camera_system.js,
  mat_physics.js (surface impact), arena_module.js, arena parameters.json,
  arena_physics.py, beats.json, climb_guides.json (parkour), Street League
  camera/physics inventory + CAMERA_FIX (camera collision/spring/replay gaps).
- 03-source-inventories/ (8 files, 140,818 B): GTA/UFC inventory, UFC layer,
  Tekken 7 moves census + King throws index (bail/throw pose bank),
  WWE 2K26 decode notes, FiveM/GTA V held-stack manifest, GTA VI systems
  registry (md+json).

## Per-source held counts (audited Dec 26)
Workspace top-level dirs / mhvnsnt/M-Endorphin tree paths (4,781 blobs):
- WWE 2K26/22/19: 8 workspace dirs; M-Endorphin 3 paths. Held: 2K26 arena/shell
  GLBs, referee, clips, move-bank registries, CAS GLBs (XXXSL/Bannon, large —
  indexed here via decode notes, not duplicated). 2K19: no separate held dir found.
- Tekken 7/8: 20 workspace dirs; M-Endorphin 0. T7 throws/census packed.
  T8: frame data held, meshes held 0 (Western Heart record).
- GTA V/VI + FiveM: 49 workspace dirs; M-Endorphin 90 paths. GTA V/FiveM stack
  held (manifest packed). GTA VI held = saves/layout/catalogue/schema only,
  0 RAGE/meshes/clips/solver values — nothing to pack, named not faked.
- UFC: 0 workspace dirs; M-Endorphin 5 paths (inventory/layer docs packed).
  UFC 6 owned, nothing held as files.
- Endorphin/Euphoria/OpenDMS: M-Endorphin 580 paths. Only free Learning
  Edition 2.7.1 legitimate; OpenDMS is the wired equivalent, packed.
- Lyra/Unreal: 0 held in packs. Unreal 5.9 download/pieces owed (Bastard lane);
  no Lyra files held. GAP.
- Wrestling Empire / MDickie: 0 held files found. GAP.
- God Within: 0 held files found. GAP.
- Street League Football: 1 workspace dir (camera inventory packed); game not
  owned, purchase needs owner money word. Physics template only.
- Fire Pro Wrestling: 0 held. GAP. Gang Beasts: 0 held (2 M-Endorphin paths
  are Phoria GTA IV gang ped files, NOT Gang Beasts — not counted).
- Human Fall Flat: 0 held files (grabbing model referenced in M-Endorphin
  vision docs only). GAP.
- Toribash: M-Endorphin 17 paths; system doc packed, vendor torille scripts held there.
- Skate/BMX/stunt external material: 0 held dirs. Breakbones' own held stunt
  material is already in mhvnsnt/Breakbones-hall-of-meat (public/data/poses.json,
  scoring.json, spots/*.json, src/physics/ragdoll.ts, src/game/bike.ts,
  menu skateboard/bikes/parkour/vehicle art, Laura/Karlach GLBs).
- Also talked about: SF6 (2 dirs, frame data), Exanima (M-Endorphin 111 paths,
  physics refs), MUGEN/FightingEngine (Western Heart), Godot (XXXSL/Bannon).

## Gaps to 100% (named, next pulls in order)
1. Rider/gear/effects: no small exact held gear/effects files found to pack —
   pull from WWE 2K26 CAS/attire + Tekken customization already held in
   XXXSL/Western Heart trees, outfit/limb clearance gated by self_collision_v2.
2. Lyra/Unreal, Wrestling Empire/MDickie, God Within, Fire Pro, Gang Beasts,
   Human Fall Flat: 0 held — fetch top-level decoded routes before claiming.
3. GTA VI ragdoll/Euphoria solver values: 0 held, save/layout only.
4. Wire order for Savi/dev: 01 blueprint+Jolt into ragdoll.ts joint limits/
   break thresholds -> hospital-bill scoring; 02 camera collision/spring +
   mat/surface impact into stuntWorld; 03 pose bank into bail poses.
