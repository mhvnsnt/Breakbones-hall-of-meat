# Breakbones physical damage visuals — Muse Fringe, Jan 1 2027

Owner 22:58 CST: broken bone sticking out of skin, dent in head,
physical damage and wear/tear like GTA 6 / VR games. Fairness ruling
22:57 CST: head off counts ranked, shredded pieces = Totaled.

## Research (pre-done first)
- GTA V ped damage: blood decals / damage decals / damage packs
  layered per ped, `ResetVisibleDamage` clears (MenyooSP docs,
  registry only, GPL). Gore mods: wound size by caliber/energy,
  wounds dry over time, clothing soaking, 3D head deformation wound,
  wound textures with bone; vanilla wound cap 15, mods raise to 150.
- Blade & Sorcery (VR): pierce/blunt/slash/burn decals on characters
  and weapons, wound/gore/armor-dent decals, dismemberment, player
  wounds visible, gore toggles in options. Mods: per-zone bleed
  multipliers, stump bleeding + prosthetics.
- GTA VI: no public decomp/code held; mechanics registry only.
- Vendored actual MIT files: three.js DecalGeometry +
  BufferGeometryUtils + LICENSE, `bases/physical-damage/three-decal/`
  (head 631b2cba). Decals project onto the actual mesh at impact
  point/normal, never square-crop cards.

## Wired `src/physical-damage/physicalDamage.mjs` gate PASS 19
- 16 regions, damage 0-100 each. Tiers clean/bruise/cut/swelling/
  fracture/compound (boneProtrusion through skin)/crushed, each
  with visuals + limp + bill ($900 bruise to $210k crushed).
- Head table: blackEye, swelling, dentMorph depressed skull $96k,
  crushed $240k.
- Impact kinds blunt/cut/pierce/blast/burn scale damage; hard cut
  severs (stumpCap, amputation bill leg/arm/hand/foot, head $250k
  ranked per owner ruling); shred() = Totaled $0 unranked.
- Impairment: limp, speed multiplier, arm guard, grip penalty feed
  locomotion/combat, not just looks.
- Wear/tear: clothing wear tracks impacts, persists through
  hospital reset, repair at garage/shop $12/point.
- Decal pool 96/rider oldest-fade, wounds dry 240s (GTA lesson).
- Gore setting full/reduced/off (Blade & Sorcery lesson); reduced
  hides protrusion/soak, bill unchanged.

## Savi wiring
Spawn decal/morph per tier-change event at impact point; bone
protrusion = small bone mesh parented to limb bone at fracture
site angled through skin; dent = head morph target; swell/bend/
crush morphs per region; limp/guard in walk; receipt lines from
bill(); gore toggle in options preview-first menu. Proof film:
bruise->compound shin close-up, head dent, sever + stump, wear
tear, gore toggle, receipt. No burned labels. Zero deletions.

— Muse Fringe
