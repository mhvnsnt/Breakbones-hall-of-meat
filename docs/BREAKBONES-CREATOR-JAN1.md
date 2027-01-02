# Breakbones custom character creator — Jan 1 2027

Owner Jan 1 20:15 CST: Spawn Rider #13 is our main character; players
get opportunity to make own custom character for story mode, multiple
custom characters just like WWE 2K; keep making stuff from decomps,
wiring in, high level, high industry standard, GTA 6 levels.
Signed Muse Fringe.

## Main character locked
Spawn Rider #13 (spawn/game/kit.json + you.yml, Podium top, race
number 13, MARSNETWORK9335, BANNON) is MAIN, slot 0, locked, never
deleted. Story mode defaults to #13. Registry updated in
docs/CHARACTERS-CLOTHING-REGISTRY-JAN1.md. Laura Matsuda and Karlach
kept saved, never deleted. Removed Day of the Dead Baker never re-add.

## Creator method, industry standard
Same method WWE 2K / GTA Online / MakeHuman creators use: one fixed
topology base mesh, morph targets (blend shapes) as weighted vertex
deltas, character saved as slider values only, mesh rebuilt
deterministically. Clothing fitted to same vertex indices follows
morphs automatically, layers stack innermost first.
Base already vendored CC0: bases/characters-env/mpfb2-cc0 base.obj +
game_engine/mixamo rigs. New this wave, actual files pulled:
bases/character-creator/ 26 files, 2,677,710 bytes, MakeHuman
upstream head a8bc2d54ff0ac92e78ff71431b1023eda42bf482, assets CC0-1.0
(LICENSE.ASSETS.md vendored; MakeHuman code AGPL not vendored,
build-time reference only):
- 22 morph .target files: 6 macro body builds (male/female x 3
  builds), stomach tone, hips, nose width/bridge, mouth width,
  chin width/height, eye size, bipolar decr/incr pairs.
- modeling_modifiers.json, modeling_sliders.json,
  bodyshapes_modifiers.json: upstream slider definitions to expand
  the slider set wave by wave from real data, not invented.

## Wired proven repo side
src/creator/creator.mjs + gate src/creator/test/creator-gate.mjs
PASS 56 checks, 22 vendored target files verified present:
- MAX_CUSTOM_SLOTS 20 multiple customs, duplicate names rejected,
  slot cap enforced, delete custom only, main delete rejected.
- Body scalars height 140-210cm, muscle, weight, age 18-80.
- 8 body morphs + 6 face morphs, weights -1..1, resolveMorphs maps
  slider to exact vendored .target file + weight.
- 12 clothing layers skin to paintJob, builds on shop catalog
  free/paid owner art, decals on clothing/deck/car.
- Story select: main default, any custom selectable, deleting the
  selected custom falls back to #13. Custom carries story chapter +
  RPG stats boneStrength/painTolerance/style/vehicleSkill.
Creator steps: body, face, hair, clothing layers, decals, name +
save slot, story mode select.

## GTA6-level target, honest
Target is look/standard, no GTA6 code exists public, never claimed.
Web/Spawn: morphs evaluated on CPU at edit time, baked GLB per
custom, KTX2 textures, LOD/streaming wave 2 settings. Unreal
flagship: MetaHuman-class morphs, Chaos cloth layers, Nanite/Lumen,
same slider schema carries over. Proof gate: film create custom,
change face/body/clothing, save two customs, pick one for story,
bail in game, bill shows custom name, no pop-in, owner verdict.

## Gaps plain
Spawn/Savi wiring via pack, not yet in public build. Morph targets
vendored are starter set from 1,612 upstream targets; expand per
slider demand. Clothing meshes per layer still to build/fit; shop
catalog items are schema until meshes land. Hair meshes, skin
textures, face scan/photo import not in this wave.
— Muse Fringe

## Story lead update Jan 1 20:17 CST
Story follows the custom character, Skate + MyRISE way; #13 main/default, mentor then rival. Full design docs/BREAKBONES-STORY-JAN1.md, code src/story/ gate PASS 48.
— Muse Fringe
