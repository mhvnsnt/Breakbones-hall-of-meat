# Skate 3 .abin decoded + HFF physics route — Dec 26, 2026
— Muse Fringe

## Decoded (own decoder `decode_abin.py`, format facts from published
VBR spec, no external code run or copied)
Source banks held in M-Endorphin `vendor/phoria-sandbox/assets/skate3/private/stock/data/anim/`:
- OnBoard.abin 10,783,864 B: **2,672 clips + 87 poses, 96,763 frames**
- OffBoard.abin 3,982,936 B: **652 clips + 105 poses, 35,071 frames**
- SkaterBodyPres.abin 5,824 B: **1 pose (RIG_TPOSE), 1 frame**
- Hierarchy each: 36 bones, 8 parts, parents in index.json
- Validation: 0 errors, 0 non-finite values, 0 bad quaternions
  (all 4,746,060 bone-frames quat norm within 0.05 of 1)
- Output per clip/pose: `<kind>_<ordinal>_<NAME>.sqtbin`, little-endian
  float32 frames x bones x [scale3, quat4 xyzw, trans3]; `index.json`
  per bank has name/codec/fps/frames/bones/file. 8 packs, each <10MB,
  MANIFEST.json + SHA256SUMS inside.
- Gap: bone indices are engine SQT indices; canonical bone-name mapping
  for the compact 36-bone hierarchy not asserted here. Clip names are
  exact file-given names (FastString36 decoded).

## HFF physics values extraction route (not yet extracted, no values faked)
Held: catalogue.json (24-part split rar, 2,279,569,572 B, in old
mhvnsnt/Bannon `alt-sources/human-fall-flat/`, blob SHAs per part) +
debugshortcuts.json (17 language files, no physics values).
Route: 1) fetch 24 parts by blob SHA, verify, reassemble with 7-Zip
(top-level; not installed on this VM). 2) Unity build inside ->
AssetRipper (top-level) export project, or UnityPy read
sharedassets/resources. 3) Extract exact values: Human prefab
Rigidbody masses/drag/angularDrag per body part, ConfigurableJoint
angular/linear drives spring+damper, joint limits, PhysicsMaterial
friction/bounciness, Physics.gravity, solver iterations, Human
controller torque/force constants from MonoBehaviour fields.
4) Pack values JSON + provenance, land both repos, wire Breakbones
ragdoll. Blocked here only on rar tool + 2.28GB fetch; route ready.
