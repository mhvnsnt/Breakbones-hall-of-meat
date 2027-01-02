# Bullet-time decomp/mod bases — Muse Fringe, Jan 1 2027

Owner order Jan 1 22:30 CST: get decomps for Killer Bean / Max Payne /
Dead to Rights / GTA focus, pull the files, wire them into Breakbones.
Actual files vendored below, MIT only, licenses kept. No retail game
bytes, no commercial code/assets/branding in this repo. In-game name
stays **Focus**. Wired values: `src/bullet-time/bulletTimeDecomp.mjs`
(gate PASS 23) on top of `src/bullet-time/bulletTime.mjs` (PASS 30).

## Vendored actual files

| Folder | Upstream | Head | License | What it proves |
|---|---|---|---|---|
| `gtaiv-bullettime-killcam/` | HerbalZebra/GTAIV-BulletTime-KillCam | `cb5f6ca1` | MIT | GTA IV bullet-time mod source: scale 0.30, ramp in 0.15s, ramp out 0.30s, linger 0.35s, SET_TIME_SCALE native, never fights mission slow-mo; Max Payne 3-style kill cam normal 0.2 / slowest 0.05 stick speed |
| `maxpayne-modernization/` | beppegoodoldrebel/MaxPayne-ModernizationPatch | `e3a6b626` | MIT | Max Payne 1 reverse-engineering docs: speed plateaus 0.2/0.5/0.8 (only 0.2 is bullet time/shoot-dodge), audio frequency ramp 1.0→0.92 in 30ms steps of 0.0125, meter/active/speed offsets |
| `max-payne-recomp/` | aldotoa/max-payne-recomp | `d1821bfc` | MIT | Max Payne static recompilation, bring-your-own game files; fps/virtual-clock doc |
| `killerbean-nx/` | ChanseyIsTheBest/killerbean_nx | `1c9cdaea` | MIT | Killer Bean Unleashed Switch loader port; contains no game code/assets, needs owner's own copy. Proves no public retail decomp to pull |
| `deadtorightsr-recomp/` | zonehammer/DeadToRightsR-Recomp | `25b9960f` | MIT (own source) | Dead to Rights: Retribution recomp; `dtr_cheats.cpp` locates focus (slow-motion) charge: player+1504 focus, charge data+792 vs max focus+12; `dtr_fps.cpp` timestep/scale handling |

## Registry only (no files vendored, by license/retail rule)

- Killer Bean (2026 Early Access): no public decomp/mod source found;
  no official mod/Workshop support confirmed. Mechanics from developer
  posts/wiki: Dramatic Points meter starts 100, Bean Time slows game,
  dive slows time, Perfect Dodge +10 Dramatic / +15 Stamina, dodge
  costs 5 Stamina, Sonar 5 Dramatic. Cheat-table field names seen
  (Player Dramatic, Dramatic Depletion Factor, Speed Slowmo) — names
  only, no table vendored.
- Max Payne 1/2 retail: hourglass ~15s, kill +12% (tough +17% MP2),
  shootdodge 10% cost / ≥1% min (MP1), MP2 efficiency +40%/kill hold
  5s decay 15%/s world 0.60→0.20, passive refill ~90s, start >7%.
  Researched values with sources in the Jan 1 doc; no retail code.
- Dead to Rights 1/II retail: adrenaline meter, hold dive ~1s enters
  slow-motion dive, depletes slowly, replenishes quickly; disarm/
  finisher refills. Guide values only.
- GTA V retail: Franklin Driving Focus capacity 10s→30s with Special,
  refill drift / near miss / wrong side / ≥90% top speed. Decompiled
  script repos are retail-derived: registry only, never vendored.
  GTA V focus mod darkreco/GTA5-ENHANCE-FOCUS-MOD (no license):
  registry only — defaults timescale 0.40, 6s duration, 12s recharge,
  min charge 0.15 noted, no code copied.
- Max Payne 3 recomp (ChaosTheory1075/mp3-ps5) and Max Payne VR mod
  (HavelisCZ/max-payne-vr, MIT): registry; VR/recomp code not needed
  for Focus values, heads recorded in doc.

## Wired into Breakbones

`bulletTimeDecomp.mjs`: SOURCE_VALUES exact table, GTA IV ramp/linger
wrapper (mission/external slow-mo never overridden upward), Killer
Bean perfect-evade +10, Max Payne audio frequency ramp, KillCam scrub
scale 0.05–0.5 for photo/replay. Existing Focus fairness unchanged:
style bonus only, bill dollars never inflated, airtime sim time.
