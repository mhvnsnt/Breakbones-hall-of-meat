# M-Endorphin pull-over into Bannon — Dec 18, 2026

## Owner direction (relayed verbatim by coordinator; coordinator lands AGENT_COMMS)

- Dec 18 17:30 CST: animations clean like M-Endorphin repo; pull all that
  over to Bannon. Owner yes run Bannon-next code anyway.
- Dec 18 17:35 CST: Bannon running/walking good, targeting/weighting
  rig/models not good. Perfect animations/skeleton/rig M-Endorphin — take
  FIXED version + all clean source animations over Bannon integrate fix
  animations/rig. Universal roster referee-clean physics variants.
- **Dec 18 17:39 CST CORRECTION (supersedes 17:35 wording): did NOT say
  targeting/weighting not coming across. Everything M-Endorphin that
  fixes/corrects animations comes over and stacks onto Bannon models —
  missing/broken/all animations. Bannon characters NOT into M-Endorphin.
  Pull everything that moves/corrects animations, NOT procedural
  models/ring. Cleaner source mapping/mechanics hand-in-hand.**

Base: Bannon-game origin/main `3c2d523`, branch `lane/handcuff-endo-dec18`,
local commit only (coordinator lands). M-Endorphin main `77a565c` +
Dec 18 stack (reversals / tired / more-perfect / lane4 / land-staged
staging checked; more-perfect triage is the gate source of truth).

## Bank difference — exact counts, both sides (measured Dec 18)

| Bank / registry | Bannon (3c2d523) | M-Endorphin (77a565c + Dec 18) | Overlap / missing |
|---|---|---|---|
| Decoded raw clips held | clips-animit **5,801** files | registry source clips **3,884** unique (2,471-entry set) | **3,009** shared; **875** M-Endorphin source clips missing from Bannon clips-animit; **2,792** Bannon clips not in M-Endorphin registry |
| Registry entries | move-bank **14,999** records (bound_file 1,039; bound_code 77; verified 1,684; file-known 11,727; paired atk/vic 264) | **2,479** unique (2,480 entries, spear4 duplicate retired); paired **1,450**, singles **1,029** | Bannon bank is the universe map; M-Endorphin registry is the gated, paired, source-exact subset |
| Gate-pass clean | endorphin-guides **57/85** pass new source-exact gate (below) | evidence gate **2,336/2,479** pass (paired 1,385+1, singles 943+7); fails: end_unsettled 104, pelvis_penetration 17, no_contact 13, below_floor 9, joint_speed 2 | **1,755** entries gate-pass AND every source clip already in Bannon = wireable now; 573 gate-pass clip-missing; 8 clip-status-unknown (rebuilt not-exact, no source_clips recorded); 143 gate-fail quarantined with reasons |
| Paired material | pairs-animit **216** files; endorphin-guides 85 (34 paired / 51 single, all 15 Hz legacy); k26-opponent-tracks **28**; baked K26 manifest **150** entries / 97 unique hashes (52 raw in clips-animit) | paired **1,450**: exact J_Opponent frame-0 **587**, exact per-frame _root yaw **863**, not-exact **0** | Bannon native grapple plays baked-manifest pairs; registry now classifies every pair by exact mode |
| Baked/studio clips | assets/moves/clips **2,196** files; strike pool **141** clips / 24 buckets | none (guides only, procedural bodies — do not import) | Bannon-only |
| Reversals | no reversal census | **90** reversal-named entries, **83** gate-pass (paired 40 / singles 50 in census); any-to-any design + 3-chain proof | Pulled into registry (reversal rows flagged by name); chain mechanics documented, not yet engine-wired |
| Tired branches | stamina systems in engine, no branch census | tired = branch inside a motion (bank named hits 5, tired/stamina named 0); paired end-state census A-up/D-down 495, A-down/D-down 222, A-down/D-up 267, A-up/D-up 376, low 89; fresh+tired groups 86 | Physics variance downHold/recovery is the continuous form; branch selection owed |
| Extraction | bank decode bound 1,039/14,999 | archive extraction **0/7,224** motions (Oracle runners offline) | Shared gap, same denominator |

### Mechanics present each side

Bannon already had: native grapple pairs default (ANIMFIX v1.8, aim
stand-down, baked-native fallback), ANIMFIX loco/getup/react/action clip
authority + two-slot crossfade + de-pop + foot IK, self-audit gate
(discontinuity/phase/blend/root/facing/foot-slide/bone-stretch/below-floor
+ arm X/behind outside grapple), model cleanliness gate, endo guide batch
check, opponent tracks, grapple delivery variance (steer pitch/twist,
variant powMul, stamina), referee-clean 175-joint roster (main-clone lanes
ahead of this base).

M-Endorphin had that Bannon did not: source-exact FK standard + gate
(joint error 0 by construction), exact pairing rules (J_Opponent frame-0
rigid / per-frame _root yaw, no guessed toggling, not-exact quarantined),
full-animation branch completeness (moveset-preview segment, settled end,
downed body never slides inward), evidence-gate thresholds with warn
classes, placement-corrected re-gate (Dec 17 guides_source_all misplace
defender at origin on ~590 paired entries — **do not proof-show or import
those guide files as-is**), physics variance on top (angle/velocity/
torque/stamina/mass), reversal any-to-any design, tired-branch census,
fresh-vs-tired branch data.

Bannon-only mechanics stay: locomotion (owner: running/walking good — not
touched), arena/ring/crowd, roster models, HUD, game modes. Procedural
M-Endorphin bodies/ring do **not** come over; Bannon characters do **not**
go into M-Endorphin.

## What was pulled over in this lane

1. **Source-exact registry** — `assets/moves/2k26/source-exact-registry.json`
   (491 KB, no binaries): all 2,479 unique entries, file-given names only,
   pairing class, evidence-gate verdict + fail reasons, clip hashes,
   Bannon-held status per entry (`wireable-now` 1,755 /
   `gate-pass-clip-missing` 573 / `gate-fail` 143 /
   `clip-status-unknown` 8), reselect candidates for end-unsettled.
   Rebuild: `node tools/endorphin/build_source_exact_registry.cjs`
   (import: `tools/endorphin/m-endorphin-registry-import.json`).
2. **Source-exact gate** — `tools/endorphin/source_exact_gate.cjs`: JS port
   of M-Endorphin `quality_gate.py` + Dec 18 evidence revisions +
   handcuff/behind-back + arm-X + full-branch completeness (settled end,
   end pelvis state). Adversarial self-test PASS (10 defect cases +
   pairing classes). Run on Bannon's 85 endorphin-guides: **57/85 pass**;
   fails facing-snap 20, body-penetration 6, end-unsettled 6,
   below-floor 1, arm-X-cross 1 — those 28 are not clean proof until
   reselected/rebuilt; all 85 are 15 Hz legacy (warn, re-extract owed).
3. **Exact pairing in game** — ANIMFIX v1.9.0: registry lazy-loaded,
   pairing/gate lookup by clip hash (`endoPairingFor`, unknown stays
   unknown), J_Opponent frame-0 placement read from the attacker clip's
   own track and stamped `f._afxNatOpp` (the pose bind skips the track;
   placement is data for the engine dock, never guessed), tallied in
   `BANNON_ANIMFIX.stats().endo`. Note measured: ANIMFIX `rootFix`
   premultiplies a constant frame-0 yaw inverse, so per-frame _root
   turn/twist relative rotation is preserved (conjugated by a yaw) —
   equivalent to exact per-frame root yaw up to one global rigid yaw,
   which the engine owns. Defender dock placement from `_afxNatOpp` is
   the named next wiring step for the grapple lane (arm-rig lane owns
   body placement; not moved here).
4. **Physics variance** — `tools/endorphin/physics_variance.cjs`, spliced
   verbatim into the ANIMFIX brick by `tools/endorphin/sync_endo_brick.py`
   (idempotent; injects both HTML files; `index.html` = byte copy parity).
   Hooked at the grapple delivery build point (`grappleDeliver`, both
   `BANNON_v150.src.html` and `BANNON_v150.html`): entry angle from
   lateral aim, torque from craneTwist, both stamina ratios; carry/lift/
   down-impulse vary post-contact, source core intact. Identity at
   neutral; `window.ENDORPHIN_PHYSICS=false` restores exact old delivery.
   Two measured deliveries, same toss slam (vH 1.7, vV 2.5, downImp -0.4):
   fresh/fast/angled/heavy (+28°, 3.4 m/s, 110 vs 82 kg, +18 Nm) →
   vH **2.465**, vV **2.779**, deflect **23.7°**, downHold 1.07;
   tired/slow (−6°, 1.2 m/s, 78 vs 105 kg, stamina .30/.25) →
   vH **0.935**, vV **2.108**, deflect −6.5°, downHold **1.34**,
   recovery **1.27**. Same move, measurably different delivery.

## What remains (denominators)

- 573 gate-pass entries need source clips fetched into clips-animit
  (875 unique clip hashes missing; M-Endorphin fetched them from
  mhvnsnt/Bannon archive — same route, hash-verified, chunked landing).
- 143 gate-fail entries quarantined: 104 end-unsettled (92 have longer
  same-name gate-pass reselect candidates in registry — branch identity
  verify per entry before swapping), 17 pelvis, 13 no-contact,
  9 below-floor, 2 joint-speed teleports.
- 85 Bannon endorphin-guides at 15 Hz: re-extract at 30/60 Hz; 28/85
  gate-fail reselection. Dec 17 M-Endorphin guides_source_all parts
  must be rebuilt with J_Opponent placement before any import (~590
  defender-at-origin entries).
- Defender dock from `_afxNatOpp` + reversal any-to-any engine wiring +
  tired-branch selection from registry end-states.
- Bank decode 1,039/14,999 bound; archive extraction 0/7,224 (Oracle
  offline) — unchanged shared gap.
- In-game video proof of native pair + variance deliveries owed by
  coordinator/integration lane (this lane: code + gate + registry,
  local commit only, no push).

## Ranked next

1. Fetch the 875 missing clip hashes (573 entries become wireable;
   wireable 1,755 → 2,328 of 2,479).
2. Engine dock placement from `_afxNatOpp`; video proof two deliveries.
3. End-unsettled reselection (92 candidates) + 15 Hz guide re-extract.
4. Reversal chain wiring from the 83 gate-pass reversal entries.
