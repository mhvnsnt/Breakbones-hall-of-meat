# Breakbones actual asset packs — Dec 26, 2026
— Muse Fringe

Real files, not docs. 24 packs, each <10MB, MANIFEST.json + SHA256SUMS inside
every pack, exact source repo/path per file. Sizes verified against source
repo trees (0 mismatches).

- arena-2k26 (2 packs, 8 files): WWE 2K26 arena LOD + curtain/header/wall
  bakedfile01 GLBs. Full arena2k26.glb (14MB) and fleetcenter (31MB) stay in
  Bannon-game, not duplicated.
- arena-props (1 pack, 23 GLBs), arena-2k19 (5 packs, 17 files: 8 arena GLBs
  + stats/README).
- firepro-themes (7 packs, 60 OGG): all Fire Pro theme_music OGGs held.
- hff-physics (1 pack, 2 files): catalogue.json + debugshortcuts.json actual
  data. GAP: HFF physics values are NOT extracted — game is a 24-part split
  rar (2.28GB) in old mhvnsnt/Bannon archive, not reassembled; AssetRipper
  extraction still owed. No values faked.
- endorphin-tracks (2 packs, 7 files): guides_rope/spear/wave1.js +
  mendo-missing motion-track parts 1-4 (json.gz).
- tekken-throws (4 packs, 273 files): 270 actual King throw clip JSONs
  (game/assets/anim/t7/king/throws/) + skeleton + throw inventory/pairs
  index (267 indexed throws).
- skate-bmx-ragdoll (2 packs, 19 files): Skateboarding.fbx + clip, Skate 3
  OnBoard/OffBoard anim banks + scoring/files data, GTA SA Bmx + Ragdoll
  source. GAP: no held BMX game material beyond GTA Bmx source.

Wire into Breakbones: arena GLBs as stunt arenas, Fire Pro themes as menu/
results music, Endorphin tracks + Tekken throws as bail/pose bank, skate
banks for board animation. Owner play-test decisive; partial not 100%.
