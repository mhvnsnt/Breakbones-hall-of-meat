# MODEL REGISTRY — Breakbones (source floor rule)

Audited 2026-12-14. Every model's full source ships untouched; the driver
repairs hierarchy at load with `attach()` (rest world transforms preserved,
bind pose/skinning unchanged — counts in == counts out, nothing removed).

## Laura Matsuda — `public/models/laura_matsuda.glb`
- SHA-256: `805477787665614fae6ea6cced29e2255073452ab682893ab575a54e5c210a25`
- Size 5,805,772 B · nodes 213 · **joints 200** (197 deforming; non-deforming: DEF-eye_iris.L/R, Glasses)
- Meshes 12 · primitives 17 · **shape keys/morphs 0** · textures 17 (13 images) · materials 17 · animations 0
- Rest proportions (source units): mesh height 1.530 m, width 1.025 m; pelvis y 0.769, chest (spine_03) y 1.116, neck y 1.282, head y 1.313; shoulder joints x ±0.136; thigh 0.384 m, shin 0.375 m, upper arm 0.186 m, forearm+hand 0.215 m
- Rig: UE-style names interleaved with DEF segment bones (thigh_l → DEF-thigh.L.001 → calf_l → DEF-shin.L.001 → foot_l); ~55 bones (face, DEF-pelvis.L/R, clavicles, breasts, thighs, upper arms) parented FLAT to Armature in source — repaired at load
- In-game scale 1.234 (head-bone rule) → height 1.887 m, pelvis 0.94 m, feet plant 0.07 m

## Karlach "Mama K" — `public/models/karlach.glb`
- SHA-256: `8479c644f98c2543c49db690046188f17ab2dfbb18dd5eddee2c9977bcb67220`
- Size 22,278,668 B · nodes 191 · **joints 180** (179 deforming; non-deforming: hip root)
- Meshes 10 · primitives 30 · **shape keys/morphs 0** · textures 26 (15 images) · materials 30 · animations 0
- Rest proportions: mesh height 2.109 m (horns; head bone y 1.804), width 1.551 m, tail to z −1.361; pelvis y 1.174, chest y 1.504, neck y 1.714; shoulder joints x ±0.192; thigh 0.523 m, shin 0.464 m, upper arm 0.304 m, forearm+hand 0.324 m; tail chain TailRoot→Tail07 (8 bones, parented to pelvis)
- Rig: UE-style names but spine/arms/legs parented FLAT to non-deforming `hip` root in source — repaired at load
- In-game scale 0.898 (head-bone rule; old total-height scale shrank her by the horns) → height 1.894 m, pelvis 0.94 m, feet plant 0.07 m

## Day of the Dead Baker — `public/models/baker.glb`
- SHA-256: `7f525391143b80995a2c7d5fc0973e39ae831748aa6797414eb00ee20357cb2e`
- Size 307,752 B · nodes 36 · **joints 25** (22 deforming; non-deforming: HeadTop_End, Toe_End ×2)
- Meshes 10 · primitives 31 · **shape keys/morphs 0** · textures 0 (materials/vertex color) · materials 9 · animations 0
- Rest proportions: mesh height 1.634 m; hips y 0.900, chest (Spine2) y 1.170, neck y 1.315, head y 1.390; shoulder joints x ±0.175; thigh 0.385 m, shin 0.396 m, upper arm 0.245 m, forearm 0.210 m
- Rig: clean Mixamo hierarchy — correct as shipped. **Was not loading at all**: GLTFLoader sanitizes `mixamorig:LeftArm` → `mixamorigLeftArm`, role matcher required the colon → all roles missing → fallback dummy. Fixed in matcher.
- In-game scale 1.165 → height 1.904 m, pelvis 0.94 m, feet plant 0.07 m

## Role mapping (17 roles, verified anatomically per girl)
pelvis/spine/chest/neck/head, upperArm/foreArm/hand L+R, thigh/shin/foot L+R.
Left/right verified by measurement: left hand/foot land on physics-left (−x)
standing and mid-bail for all three; elbow pole back+down, knee pole
forward; face bones (eyes/teeth/jaw) follow the head after repair.

## Proportion proof (headless harness, real driver code, 2026-12-14)
Segment lengths (upper arm, forearm, thigh, shin ×2, pelvis→spine,
chest→neck) measured at rest vs driven standing vs driven spread-eagle
bail, 90 frames each: **max deviation 0.0000 m for all three girls, both
states.** Pelvis sits at physics 0.94 m, feet plant at 0.07 m, face
bones track head height in bail (Laura eyes y 3.39 at pelvis 2.60).
No WebGL renderer on this VM — on-screen screenshots still owed after
landing (menu → each girl standing, riding, mid-bail close-up).
