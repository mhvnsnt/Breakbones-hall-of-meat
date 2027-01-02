# Breakbones Characters and Clothing Registry (Jan 1, 2027)

Owner Jan 1 20:07 CST: character with 13 jersey noticed, how many
characters, saved as characters, clothing saved so they do not get
deleted, add more characters/customization/environment/textures/
buildings, upgrade looks toward GTA 6 levels. Signed Muse Fringe.
Audit head: main d031a1b8 (v125 pull + shop lane landed parallel).
Zero deletions. This registry is protection: nothing listed here gets
deleted or replaced without owner word.

## Answer plain
- Characters saved: 3 total. 1 Spawn avatar (the #13 jersey rider),
  2 GLB characters in repo web build (Laura Matsuda, Karlach Mama K).
- Clothing saved: yes. #13 kit is a file, spawn/game/kit.json, worn by
  spawn/game/you.yml avatar. Shop catalog src/shop/shop.mjs already
  lists jersey-13 free, saved, never deleted.
- Textures today: mostly generated canvas textures, no PBR image sets
  in game code. That is the upgrade gap this wave starts closing.

## Characters exact
| Character | Where saved | Size | Rig | Proof |
|---|---|---|---|---|
| Spawn Rider #13 | spawn/game/kit.json (1,072 B, git blob 2328a522, sha256 eae23222) + spawn/game/you.yml (138 B) | kit only | Spawn avatar, anatomy.js 15-point body, 36-transform stream | design.md Dec 26: #13 jersey, dressed limb fitting |
| Laura Matsuda | public/models/laura_matsuda.glb | 5,805,772 B | 200 joints, 12 meshes, 17 textures | MODEL_REGISTRY.md sha256 80547778, menu public/menu/laura.png |
| Karlach Mama K | public/models/karlach.glb | 22,278,668 B | 180 joints, 10 meshes, 26 textures | MODEL_REGISTRY.md sha256 8479c644, menu public/menu/karlach.png |

Driver: src/character/characterModel.ts CHARACTERS list, hierarchy
repair at load, outfit tint Top/Pants/Cloth materials. Menu cards
src/components/MainMenu.tsx, outfit color picker present.
Removed owner order Dec 14 2026, never re-add: Day of the Dead Baker.

## #13 kit exact (spawn/game/kit.json, v125)
Wear 4 pieces: legs Track #181f35 cargo knee panel, top Podium
long sleeve zip stand collar #ff3b18 trim #ffed35 sleeve panel,
gloves #18172c trim #ffea25, shoes sneaker #fff6de/#ff4e1a.
Marks 4: race number 13 back, rescue cross chest, MARSNETWORK9335
back, BANNON back. Advertising on clothing already, per owner rule.

## Clothing/customization state
- Spawn: 1 outfit (Podium 13 kit), marks system in kit.json,
  fabric.js surface fitting, prints.js generated print textures.
- Repo web: outfit tint only, no separate clothing meshes.
- Shop schema landed parallel: src/shop/shop.mjs 15 slots, 32 items,
  decks 25 / jerseys 40 / paint 50 spoins, scoreEffect 0 gate.
- This wave: src/customization/customization.mjs character registry,
  18 slots (character/outfit/jersey/deck/paintJob core), default
  loadout, removed-character block, gate PASS 9 checks.

## Environment/textures/buildings state
- Spawn: look.js sky/PBR shader, prints.js canvas prints, venueData/
  stadium/city builders, 8 arena kits. No image texture files in
  spawn/game (394 to 424 files, all code/data).
- Repo web: src/game/stuntWorld.ts 12 canvas texture types at 512px
  (asphalt, concrete, facade, brick, grass, diamond plate, hazard,
  wood, rock, road paint, billboard, helipad), 2048 shadow map.
- Honest gap: canvas 512 textures and flat-color buildings are why
  it does not look GTA level yet. Real PBR maps + lit windows +
  streaming LOD (wave 2) is the path.

## Bases pulled this wave, actual files, license-clean
bases/characters-env/ (see README there for hashes):
- MPFB2/MakeHuman CC0 assets only: base.obj 1,749,303 B,
  rig.game_engine.json, rig.mixamo.json, LICENSE.md +
  LICENSE.ASSETS.md. Upstream makehumancommunity/mpfb2 head
  3527e72f. Assets CC0-1.0, output yours commercial. MPFB code is
  GPL-3.0, NOT vendored, build-time Blender tool only.
- ambientCG CC0 PBR 1K JPG: Asphalt010 + Concrete034, Color/
  Roughness/NormalGL each, 6 files 5,254,879 B. NormalGL for
  three.js. License CC0-1.0, docs.ambientcg.com/license.
- Kenney City Kit Commercial CC0 50 buildings: registry route only
  this wave, download dialog blocked direct fetch. Route:
  kenney.nl/assets/city-kit-commercial, zip 3.91 MiB, GLB format,
  vendor GLB subset next wave. Stylized low-poly, background
  skyline dressing, not hero buildings. Named plain.
- Quaternius: NOT pulled. Owner banned Quaternius/statues for XXXSL
  sports league. Breakbones applicability unclear, so plain call:
  skipped until owner says Breakbones can use it. No statues either.

## GTA6-level look plan, honest web limits
Target look, not GTA6 code (no public decomp, never claimed):
1. PBR everywhere: ambientCG/PolyHaven CC0 sets 1K web, 2K hero
   surfaces, KTX2 compression, atlas, texture streaming (wave 2).
2. Buildings: modular facades, lit window emissive maps, rooftop
   props, signs/billboards Marsnetwork, Kenney skyline far ring,
   custom hero buildings near course.
3. Characters: MPFB CC0 base for new riders/civilians, Laura/
   Karlach kept, clothing meshes per slot, jersey numbers/names
   as marks, owner-art decals (shop lane).
4. Light: HDR sky, sun shadows tight (wave 2 settings), wet
   reflective ground option, fog/haze, tonemap. Web limit plain:
   Spawn/three.js will not match Unreal Nanite/Lumen; Unreal
   flagship route in docs/BREAKBONES-UNREAL-ENGINE-JAN1.md.
5. Proof gate: boot film menu instant, character select, outfit
   change, street/rooftop PBR close-up, no pop-in, owner verdict.

## Protection rule
Every character/clothing/texture in this registry: saved in repo,
hash recorded, zero deletions, new stuff added on top, approved
looks locked. Spawn pull after every Savi round keeps kit.json
byte-exact in spawn/game with manifest sha256.
— Muse Fringe

## Update Jan 1 20:15 CST — main character + creator — Muse Fringe
Owner: Spawn Rider #13 is our main character. Locked slot 0, story
default, never deleted. Players make own custom character for story
mode, multiple customs like WWE 2K (20 slots wired,
src/creator/creator.mjs gate PASS 56). MakeHuman CC0 morph targets
vendored bases/character-creator/ 26 files. Design
docs/BREAKBONES-CREATOR-JAN1.md.
— Muse Fringe
