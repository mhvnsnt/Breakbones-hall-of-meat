# Snowball Testable Method — all games, Jan 1 2027

Owner order Jan 1 2027 19:44 CST, exact intent: get the snowball working
for all of our games, figure out the testable method that works for Muse
on all games, especially wrestling, fighting and combat games, because
Muse keeps getting models, physics, combat, animations, IK and paired
stuff wrong.

Signed: Muse Fringe.

## 1. Diagnosis: why Breakbones snowballs and wrestling/fighting stalls

### Why Breakbones works
1. **One locked playable slice.** Six rides, three runs, one score:
   how high can you run up the hospital bill. Anybody can test it in
   five seconds and say pass or fail.
2. **A builder that returns a playable wave.** Savi builds, the wave is
   filmed, owner verdicts the film, next wave builds on the approved
   wave. No wave is a report about a future wave.
3. **Proof is movement.** 46-second proof film, boot to results to
   retry. Defects show in motion, owner verdict is on the real thing.
4. **Bases wired, not invented.** Skate clips decoded, Euphoria
   behaviors, Rigs of Rods soft-body, wipeout taxonomy from readable
   decomp. Gates pass on real clips with numbers (36-bone playback
   quaternion error under 1e-15).
5. **Published while building.** Public on Spawn Jan 1, plays counted,
   each upgrade wave publishes as an update. Finished pieces lock and
   compound instead of sitting in a folder.
6. **Failure is cheap and visible.** A bad bail still scores. The game
   forgives imperfect physics because injury IS the score.

### Why wrestling/fighting/combat keeps failing
Evidence from our own record:
- Bannon grapple facing bug Dec 25 2026: paired-animation dock/yaw
  inversion, cage press double-flipped defender yaw (+180 on top of
  clip root facing), Bannon faced away from a floating receiver.
  Contact median 1.267m before fix, 0.300m after shared pair yaw and
  J_Opponent frame-0 placement. The move was shown before contact was
  measured.
- Owner paired-animation spec Dec 17 2026: WWE paired animations
  direct BOTH bodies, reorienting/twisting/repositioning opponent and
  attacker during the move; a forward throw must not float the
  defender up, clip through the attacker and land behind him. Agents
  kept pairing attacker clip + receiver clip as two independent
  animations instead of one locked unit.
- Western Heart Dec 27 2026: roster dynamic clean gate-proven 19/84,
  move rows 913 wired / 881 unmapped of 1,794, fight systems complete
  0/21, weapons body-posed 10/10 in a contact harness but verified
  carry/setup/climb source clips 0/183. Wired counts moved, in-engine
  proof did not. Same proof image repeated Dec 30.
- Self-collision still open Dec 19-20: hands clipping hips/thighs
  after whole-mesh solver, walk proof where hands were not solver-run
  in scene. Numeric weight PASS alone was not eye proof.
- Walk facing bug Dec 20: facing aimed at fixed camera while velocity
  ran perpendicular; GLB roots import QUATERNION mode so rotation_euler
  writes silently did nothing. No gate asserted facing dot velocity.
- Hand-built substitutes: flat procedural shapes, painter effects,
  procedural rigs presented as progress; approved material regressed
  (Cape V22 perfect, then regressed; V29 hand effects rejected).
- Proof stills and panels instead of movement video; text dumps
  listing "not in module / not in engine" instead of doing it in
  engine; percentages without playable proof.

Root cause, plain: combat is a two-body contact problem. Breakbones
is a one-body physics problem with a forgiving score. Agents treated
paired moves like single animations, measured counts instead of
contact, and showed stills where only motion can prove contact,
facing, IK and timing. The method below makes contact measurable
before anything is shown.

## 2. Industry methods researched (Jan 1 2027)

- **Paired animation as one unit.** Commercial paired systems author
  attacker + receiver montages starting the same frame, frame 0 at the
  authored distance and facing, root motion shared, end-of-montage
  sync moves capsule to where mesh actually is and reads final yaw
  from pelvis bone. Contact IK reaches the other character's bone
  resolved from that character's pose in the same frame, weight
  ramping in/out over clip time. Wrestler finisher packs ship 12
  attacker + 12 victim sequences, ik_hand_root/ik_foot_root animated
  with root so limbs stay aligned through lifts and throws.
  Sources: adrenalinegames.pl/PairedAnimationSystem,
  gosx.m31labs.dev animation graph, 3dcghub wrestler finishers.
- **Frame data + hitbox/hurtbox/pushbox visualization.** Fighting
  standard: one data asset per move (startup/active/recovery, damage,
  boxes, cancels), deterministic fixed loop, integer frame counting,
  frame stepping, real-time box visualization, sync test and rollback
  loopback to prove determinism on one machine.
  Sources: huanmoovo.github.io Ludo Atlas fighting handbook,
  somndus-studio.com Anime Fighter Template, nsgo.games framedata.
- **Footskate is measurable and perceptible under 21mm.** ACM 2011
  perceptual study: viewers perceive foot sliding below 21mm in most
  conditions; corrected animation always preferred. So foot-slide
  gate must be in millimetres, not "looks fine."
  Source: dl.acm.org/doi/10.1145/2019406.2019444.
- **Animation audit tooling.** Per-joint velocity/acceleration/jerk,
  contact plant/lift events, foot sliding drift while planted, floor
  penetration depth and frames, deterministic report, before/after
  diff to prove a fix. Source: pypi.org/project/animationsight.
- **Golden replay / visual regression.** Fixed-clock recorded inputs
  replayed headless, golden images and frame-time baselines per
  change, catching regressions before playtest.
  Source: frumu.net/beton deterministic regression testing.
- **Contact validation numbers.** IK validation examples: soles and
  palm within 1cm of visible surface, planted foot sliding under 1cm,
  blade within 5cm / 8 degrees of target.
  Source: github.com/cmilatinov/calyx-rust issue 1082.
- **Root motion + motion matching / warping.** Interaction anchors
  warp root motion to the contact point instead of teleporting;
  stride/orientation warping plus foot placement, two-bone IK,
  look-at as a deterministic post-process chain after clip pose,
  before skinning.

## 3. THE TESTABLE METHOD (all games)

One unit at a time. A unit is the smallest thing the owner can watch
and verdict: one paired move, one strike, one character, one ride,
one scene, one episode segment. Nothing bigger is claimed.

### Step 0 — Source base exact, pre-done first
Pull the pre-decoded/decomped/mod-community base first (owner law
Dec 30). Name the exact source clip/system, file-given name, hash.
Hand-built substitute for a source that exists = FAIL, do not show.
GPL/copyleft bases are study-only for commercial builds; rebuild
clean, never paste.

### Step 1 — Lock the unit spec before building
Write the unit card: attacker clip + receiver clip (paired unit),
authored distance, facing, contact bones, contact frames, start/end
poses, camera, arena, what pass looks like. No card, no build.

### Step 2 — Build the paired unit locked together
Attacker and receiver are ONE unit: shared pair yaw, frame-0 dock
placement (J_Opponent style), same start frame, shared root motion,
contact IK targets resolved from the other body's same-frame pose,
end sync capsule+pelvis yaw. Never tune one body alone.

### Step 3 — Contact gate, numbers, before showing
All measured on the actual deformed mesh in engine, every frame:
- Hand/contact target error: median ≤ 30mm, worst frame ≤ 60mm
  during contact frames. (Bannon fix reached 0.300m median; that is
  the floor to beat, not the standard.)
- Mesh penetration attacker↔receiver, self, floor: 0 frames over
  10mm; report worst depth mm + frame.
- Facing: facing dot velocity = 1.0 ± 0.05 every locomotion frame;
  paired facing dot authored facing ≥ 0.98 at dock and contact.
- Foot slide while planted: total ≤ 10mm per plant, peak ≤ 21mm
  perceptibility limit, report worst frame.
- Root/capsule desync at move end: ≤ 20mm, yaw ≤ 3 degrees.
- Timing: contact frame exact vs card, hitstop/active frames exact,
  no one-frame pops (joint jerk spike report).
- Hitbox/hurtbox/pushbox overlay film for strikes: active box must
  overlap hurtbox on the exact active frames, whiff must not.
Gate FAIL = fix at root, do not show as fixed, do not batch more
units on a failing unit.

### Step 4 — Golden replay
Record fixed inputs + seed. Replay headless after every change.
Golden film frames + contact numbers diff vs locked unit. Any
regression in a locked unit blocks the wave. Locked units never
regress; approved material is never removed before a better
replacement is in hand.

### Step 5 — Film proof, about 1 minute, movement only
Start through gameplay: approach, dock, move, contact close enough
to read hands/feet/facing, recovery, next action. Gameplay camera
plus one contact angle. No stills as proof, no panels, no burned-in
production labels, no slow motion unless owner asks. Show the film
in the same message as the report.

### Step 6 — Owner verdict, lock or fix
Owner verdict locks the unit APPROVED with hash/version. Defects
named = fix that unit only, re-gate, re-film. Never re-ask a verdict
already given; never re-show rejected material.

### Step 7 — Publish/update + pull back
Publish the wave where the game lives (Spawn update, repo main,
build). Pull the published state back into the repo byte-exact with
manifest/hashes, zero deletions, verify on origin. Board numbers
move only on this proof, with denominators.

### Step 8 — Next unit, closest-to-done first
Repeat. Roster/board moves 20/84 → 21/84 → 22/84 on locked units,
never a bulk claim. One maker claimed per set. Wave report leads
with the finished watchable/playable unit or the exact gate failing.

## 4. Per-game application

- **Bannon / Top Rope (wrestling):** unit = one paired move
  (grapple, throw, cage press, carry). Shared pair yaw + J_Opponent
  dock, contact gate above, ropes/cage collision in gate, film
  start-to-pin. 2K26 exact base, extras on top.
- **Western Heart (fighting):** unit = one character closest-to-done,
  then one move row. Tekken 8 universal transfer fills missing/broken
  together, proven in engine per character, roster number moves one
  locked character at a time. Hitbox overlay + frame data per strike,
  self-collision zero penetration per character before lock.
- **XXXSL (combat/sports):** unit = spawn-to-hub-to-match playable
  slice, then one model clean through every animation. Board every
  message, percentages only on playable proof.
- **Cape Jones (fighting/show):** unit = one fight beat with Tekken
  systems (hit reaction, contact, grapple), V22/V27/V28 approved
  material locked exact, effects from Tekken 8 extracted/decoded,
  never hand-built. Episode rough cut is the snowball head.
- **Breakbones:** keep current loop; add contact/penetration gate to
  ragdoll/vehicle waves and golden replay per ride.
- **Shows (Bastard, God Molecule, 8 Bit Chumps):** unit = one scene
  segment on existing approved material, layered timeline, labels
  never burned in, film verdict, lock, next segment. 2D is 2D,
  3D is 3D.

## 5. Gates checklist — agent must pass before showing anything

[ ] Source base exact named, pre-done pulled, no hand substitute
[ ] Unit card written before build
[ ] Paired bodies locked: shared yaw, frame-0 dock, same start frame
[ ] Contact numbers measured in engine on deformed mesh, all frames
[ ] Penetration 0 frames over 10mm (self, other body, floor, props)
[ ] Facing dot velocity 1.0 ± 0.05; dock facing ≥ 0.98
[ ] Foot slide ≤ 10mm/plant; hand target median ≤ 30mm
[ ] End sync capsule ≤ 20mm / yaw ≤ 3 degrees
[ ] Hitbox overlay exact active frames (strikes)
[ ] Golden replay diff: no locked unit regressed
[ ] 1-minute movement film, gameplay + contact angle, no labels
[ ] Board number moved only by locked units, denominator stated
[ ] Published/landed main, pulled back, manifest verified origin
[ ] Report leads with finished unit or exact failing gate, signed

Any unchecked box = not done, say which box plainly. No partial
presented as whole, no staged presented as landed.

## 6. Copy plan for other repos

Land this doc, adapted with that game's unit definition, in:
- Bannon/Top Rope repo: docs/SNOWBALL-TESTABLE-METHOD.md, unit =
  paired move.
- Western Heart repo: docs/SNOWBALL-TESTABLE-METHOD.md, unit =
  character then move row, living board linked.
- XXXSL repo: docs/SNOWBALL-TESTABLE-METHOD.md + AGENT_COMMS entry,
  unit = playable slice then model.
- Cape Jones repo: docs/SNOWBALL-TESTABLE-METHOD.md, unit = fight
  beat / episode segment.
Each copy signed Muse Fringe, zero deletions, verified on origin,
owner law quoted. Parent agent applies copies; this lane lands the
Breakbones original.

## 7. Proposed AGENTS.md entry (parent applies)

- SNOWBALL TESTABLE METHOD (owner, 2027-01-01 19:44 CST, all games):
  one locked playable unit at a time (paired move / character / ride
  / scene segment), source base exact pre-done first, attacker+
  receiver locked as one paired unit (shared pair yaw, frame-0 dock,
  same start frame, contact IK from same-frame pose), contact gate
  numbers measured in engine on deformed mesh before showing (hand
  target median ≤30mm, penetration 0 frames >10mm self/other/floor,
  facing dot velocity 1.0±0.05, foot slide ≤10mm/plant, end sync
  ≤20mm/3°), golden replay regression diff, ~1min movement film
  proof, owner verdict locks unit, publish/update + pull back repo
  byte-exact zero deletions, board moves only on locked units with
  denominators, next unit closest-to-done first. Stills/panels/text
  dumps are not proof; hand-built substitutes for existing source =
  FAIL; locked units never regress. Full method:
  Breakbones-hall-of-meat docs/SNOWBALL-TESTABLE-METHOD-JAN1.md.
  — Muse Fringe

## Sources
- https://adrenalinegames.pl/PairedAnimationSystem
- https://gosx.m31labs.dev/docs/guides/animation-graph
- https://3dcghub.com/wrestler-finishers-volume-1/
- https://huanmoovo.github.io/ludo-atlas/en/docs/genres/fighting/
- https://somndus-studio.com/docs/aft/intro/
- https://nsgo.games/docs/api/pkg/framedata/
- https://dl.acm.org/doi/10.1145/2019406.2019444
- https://pypi.org/project/animationsight/
- https://frumu.net/beton
- https://github.com/cmilatinov/calyx-rust/issues/1082
- Owner record: paired spec Dec 17 2026, Bannon dock fix Dec 25 2026,
  Western board Dec 27 2026, snowball law Dec 20 2026, finish-first
  Dec 16 2026, pre-done first Dec 30 2026.

— Muse Fringe
