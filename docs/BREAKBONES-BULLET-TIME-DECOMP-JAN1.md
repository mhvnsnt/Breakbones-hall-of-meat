# Breakbones bullet time decomp pull — Muse Fringe, Jan 1 2027

Owner Jan 1 22:27–22:30 CST: bullet time from Killer Bean (confirmed),
Max Payne, Dead to Rights, GTA focus, bailing/sports way; "You can get
decoms for that stuff to get the files and everything that have to do
with all that to wire up into this."

## What was pulled (actual files, MIT, licenses kept)

Vendored in `bases/bullet-time-decomp/` — see registry README there
for heads/licenses per project:

- GTA IV BulletTime + Max Payne KillCam mod source (HerbalZebra, MIT):
  `BulletTime.cpp`, ini, CLEO kill-cam script. Scale 0.30, ramp in
  0.15s, ramp out 0.30s, linger 0.35s, toggle/hold/aim/shoot modes,
  SET_TIME_SCALE native, never fights a mission's own slow-mo.
  Kill cam normal speed 0.2, slowest 0.05, right-stick steered.
- Max Payne Modernization Patch RE docs (beppegoodoldrebel, MIT):
  measured speed plateaus 0.2 / 0.5 / 0.8, only 0.2 is bullet time /
  shoot-dodge; bullet-time audio listener frequency ramps 1.0 → 0.92
  in 30ms steps of 0.0125; game-speed/meter/active memory offsets;
  high-fps shoot-dodge study.
- Max Payne recomp (aldotoa, MIT): static recompilation, bring your
  own game files; virtual-clock fps doc (same motion/bullet time at
  30/60/120 fps within integration error).
- Killer Bean NX (ChanseyIsTheBest, MIT): Switch loader port of
  Killer Bean Unleashed, no game code/assets, owner's copy required.
  This is the pre-done community file that exists; there is no public
  decomp of retail Killer Bean and no confirmed official mod support.
- Dead to Rights: Retribution Recomp (zonehammer, MIT own source):
  `dtr_cheats.cpp` focus-charge location (player+1504, charge+792,
  max+12), `dtr_fps.cpp` timestep scale handling, cheats header.

## Exact mechanics values wired

`src/bullet-time/bulletTimeDecomp.mjs` gate **PASS 23**, on top of
existing Focus `bulletTime.mjs` PASS 30:

- Max Payne 1: plateaus 0.2/0.5/0.8; hourglass ~15s; kill +12%;
  shootdodge cost 10%, needs ≥1%; audio ramp exact above.
- Max Payne 2: efficiency +40%/kill, hold 5s, decay 15%/s, world
  0.60→0.20, passive refill ~90s, start >7%, tough kill +17%.
  Breakbones FOCUS already carried hold/decay/passive exact; gate now
  asserts the match so it cannot drift.
- Killer Bean: Dramatic Points start 100 (= Focus meter max);
  Perfect Dodge +10 Dramatic / +15 Stamina, dodge cost 5 Stamina
  (developer post); Bean Time + dive slow time; Sonar 5.
  Wired: `perfectEvade()` +10 exact.
- Dead to Rights: adrenaline, hold dive ~1s to enter slow-mo dive,
  slow deplete / quick replenish; Retribution focus offsets registry.
- GTA V Franklin: Driving Focus 10s→30s capacity, refill drift /
  near miss / wrong side / ≥90% top speed — already Focus refill
  events; gate asserts drift efficiency wiring.
- GTA IV mod shape wired: `createRampFocus/rampTick/rampSet` ramp in
  0.15s, linger 0.35s after release, ramp out 0.30s, external/mission
  slow-mo never overridden upward; `scrubScale()` kill-cam stick
  0.05–0.2–0.5 for photo/replay; `audioFreq()` Max Payne ramp.

Fairness unchanged: style +25% only, bill dollars never inflated,
airtime scored in sim time, 240Hz substeps, focusUsed board flag.

## Honest gaps

- No retail Killer Bean / Max Payne / Dead to Rights / GTA code or
  assets held or vendored; retail-derived decompiled scripts and
  no-license mods are registry-only in the bases README.
- Spawn wiring/film is Savi's wave from the pack; repo gate is model
  proof, not film proof. Proof owed: run/before-bail/during-bail/
  drive Focus with ramp in/out audible pitch drop, perfect-evade
  refill, receipt bill unchanged, no burned labels, publish public.

Sources: vendored files above; Rockstar support bullet-time article;
gamesavelab Max Payne 1/2 measured guides (checked Nov 29 2026);
Killer Bean Steam developer posts + wiki skills page; IGN Dead to
Rights basics; GTA Wiki special ability. Full URLs in registry README
upstreams; search-result URLs recorded in lane report.

— Muse Fringe
