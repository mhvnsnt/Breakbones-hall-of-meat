# Lane H — UFC layer for M-Endorphin: inventory + combination-map design

Date: 2026-12-15. Research/writing lane only. No code cloned or run.
Owner addition served (Dec 15, 2026, 10:19 CST, in substance): UFC
systems/mechanics/physics and WWE systems/mechanics/physics go in with
Endorphin and Euphoria, on GTA and FiveM physics, turned into dynamic
physics combat — real IK targeting from real mocap-authored moves
(WWE 2K and such), never hand-tooled moves that do not look like real
moves. Append-ready version: `VISION_UFC_ADDITION.md` beside this file.

Plain summary: **no EA UFC retail material is held** — no UFC/MMA repo,
no octagon, no EA UFC files found by the checks below. What IS held and
feeds this layer directly: (1) XXXSL's own BJJ mode work in the XXXSL
repo (position/transition code + docs, contents not re-verified today —
GitHub code-search rate limit, see §1), and (2) the WWE 2K move bank's
submission/grapple clips (armbar, guillotine, rear naked choke, kimura
family and more, by file-given name), which are real mocap-authored
paired moves and therefore the first IK-guide source for UFC-style
grappling under the no-hand-tooled-moves standard. The UFC contribution
to M-Endorphin is therefore a **systems layer** — the position-transition
graph, denial/reversal timing, grapple advantage, submission stages,
stamina/damage modulation — built on top of held retail move data and
the four vendored projects, with named fetch jobs for the open
grappling-graph data that can seed the graph. No pirated retail dumps
are proposed anywhere in this lane.

---

## 1. Inventory: UFC-related material already held

### Method (exact checks run 2026-12-15)

1. `gh repo list mhvnsnt --limit 300` → **198 repos**. Names +
   descriptions filtered for
   `ufc|mma|clinch|takedown|submission|sprawl|ground-and-pound|octagon|grappl|jiu|bjj|muay|kickbox`
   → **zero matches**.
2. GitHub code search `"<term> user:mhvnsnt"` total counts:
   UFC **14**, MMA **1,924** (see caveat), clinch **15**, takedown
   **31**, submission **34**, sprawl **8**. Item paths sampled for UFC,
   clinch, takedown, sprawl (15 each) before the API rate limit hit
   (403, user ID rate limit, 2026-12-15 16:20 UTC); MMA and submission
   item lists were **not sampled** — marked unverified below. The MMA
   count is almost certainly inflated by substring hits inside other
   words/data (e.g. base64 chunks); do not treat 1,924 as MMA content.
3. Local workspace: no `*ufc*` / `*mma*` / `*clinch*` directory under
   `~/workspace/` (maxdepth-3 find; `*bjj*` found only
   `xxxsl-git/BJJ_GI_SYSTEM.md` plus false-positive filenames).
   Grep for UFC/MMA/clinch/takedown/sprawl/submission/octagon across
   `m-endorphin-lanes/{docs,dynamic,inventory}` and `bannon-move-bank/`
   → only design mentions (GTA 6 / UFC 6 benchmark, spear sprawl
   counter, clinch struggle) and move-name index entries (§1.2).
   `~/workspace/endorphin/` and `~/workspace/opendms/` were **not**
   touched, per lane instructions.

### 1.1 Held: XXXSL BJJ mode (the closest held UFC-style system)

Code-search paths (verified as existing paths today; file contents
**not re-verified** — rate limit):

| Path in mhvnsnt/XXXSL | What the name says it is |
|---|---|
| `builds/siren_league_game/league/modes/bjj/bjj_mode.gd` + `bjj_mode.json` + `README.md` | BJJ mode implementation + data (Godot) |
| `builds/siren_league_game/tests/check_bjj_mode.gd` | BJJ mode check/test |
| `docs/HANDOFF-BJJ-MODE.md`, `review/bjj-mode/README.md` | Handoff + review docs |
| `review/bjj-mode/extract_transitions.py`, `review/bjj-mode/manifest.json` | Transition extraction tooling + manifest |
| `docs/COMBAT-DISCIPLINES.md`, `docs/SPORTS-ANIMATION-MAP.md`, `docs/DEEP-PHYSICS-GAMES.md`, `SPORTS_SYSTEMS_PULL.md`, `MATCH_TYPES_AND_MODES.md`, `SIGNATURE_MOVES.md` | Combat-discipline / animation-map / sports-systems design docs (UFC/clinch/takedown/sprawl hits) |
| `builds/siren_league_game/MOVESET_SYSTEM.md` | Moveset system (clinch/takedown hits) |
| `builds/fivem_league_v1/.../league_routebattle/data/signatures.json` (+ GAME_DISK copy) | FiveM signature-move data (sprawl hit) — note: FiveM material inside XXXSL, relevant to the FiveM lane too |

Also: `mhvnsnt/physics-playground-pwa` has clinch/takedown/UFC hits in
`content/movesets/sample-brawler.json`, realism-stack docs, and
`systems-sketches.md` (two copies) — design sketches, contents
unverified. UFC hits in XXXSL `binaries-chunks/*.txt` are base64 chunk
noise, not UFC content.

**State:** held in repo, exact completeness unverified in this lane.
**Wiring step:** before building any UFC graph node, read
`bjj_mode.json` + `extract_transitions.py` output + HANDOFF-BJJ-MODE
and lift the position/transition set already authored there into the
shared graph schema (§3). Do not re-author what XXXSL already has.
That read is fetch job U1 (§6) because this lane was rate-limited.

### 1.2 Held: WWE 2K submission/grapple move data (the IK-guide source)

From Lane E inventory (record, Dec 15) + local check today: CAMMoveData
14,999 records (8,526 named), ~32k converted anim26 clips, exact paired
alignment via `J_Opponent` (0.0 cm/frame verified on sampled motions),
contact timing held. Local `bannon-move-bank` move-name index verified
today to contain file-given submission entries including: Armbar,
Armbar 01/02, Armbar attempt, Cross Armbar, Counter Armbar, Flipping
Armbar, Jumping Armbar, Jumping Armbar Takedown, Standing Armbar,
Breaking Grip Cross Armbar, Guillotine, Guillotine Choke, Guillotine
Drop, Rear Naked Choke, Hip Toss to Submission, Kimura Clause
(name as indexed; exact clip binding per record is Lane E / move-bank
territory, not re-verified here).

**State:** held + partly wired (Top Rope bound 1,635/14,999, record).
**Wiring step:** these clips are the first guide source for UFC-style
submissions/takedowns: extract IK targets, contact points, paired
alignment and timing per the Dynamic Move Layer guide schema; the UFC
graph (§3) decides *when* a guide may start, be denied, reversed or
chained — physics decides *how it actually goes*.

### 1.3 Verified none-found (by the method above)

- No EA UFC (1–5) game files, animation banks, Frostbite data, octagon
  models, or UFC-licensed anything in any repo name/description, in
  sampled code-search paths, or in local workspace dirs.
- No MMA/clinch/takedown/sprawl standalone repo or local project.
- No held grappling position-graph dataset outside XXXSL BJJ mode.
- Caveat: code search sampled ≤15 paths per term and MMA/submission
  lists were rate-limited unsampled; a stray file inside a large repo
  (XXXSL/Bannon/WWE-2k-repo) cannot be ruled out by this check alone.
  Marked **unverified** at that depth; U1 closes it.

---

## 2. How EA UFC-style systems are structured (open sources, design level)

Sources are public controls pages, developer interviews and guides —
system structure only, no retail internals claimed. Full URLs in §7.

### 2.1 The position graph is the game

EA UFC grappling is a directed graph of named positions. Standing →
(single-collar / over-under / Muay Thai) clinch → takedown entries
(single leg, double leg, power variants, trips/throws from clinch,
pull guard) → ground positions (full guard, half guard, side control,
mount, back control, turtle, sprawl/front headlock, postured-up
variants) → submissions or get-ups back to standing. Every edge is a
transition with its own animation, duration and defensive answer.
UFC 4/5 simplified the *input* (Grapple Assist: one stick direction =
goal — get up / submit / ground-and-pound — and the game pathfinds the
graph; Legacy HUD exposes the raw directional edges), but the graph
underneath stayed. UFC 5 also has 40+ "momentum transitions": specific
edge sequences that execute at full speed regardless of grapple
advantage (guide-reported, unverified against EA docs).

Design lesson for M-Endorphin: **positions are stable control states,
transitions are contested moves.** That maps 1:1 onto the dynamic
layer: a position = both bodies held by contact constraints + balance
behaviours with a guide pose; a transition = a dynamic move guide
(§3) that can be denied, reversed, interrupted or chained.

### 2.2 Clinch

UFC 4 rewrote the clinch with Real Player Motion: clinch is entered by
locomotion + strike context, not a canned tie-up; inside it you move,
strike (knees, elbows, uppercuts), advance position (single collar →
over-under → Muay Thai plum), trip/throw, shoot, or break by moving
away. Clinch defence is directional (right stick), escape is
locomotion away, and the clinch decays — it will not last forever, so
strikes/transitions must be timed. Structure: clinch = a small
sub-graph (tie-up types as nodes; advance/trip/throw/shoot/submit/
break as edges) where both fighters keep footwork.

### 2.3 Takedowns, sprawl and denial timing

Entries: single leg, double leg (stance decides which input), power
(held) variants that lift and slam; also clinch trips/throws and
catching kicks. Defence is one held input (L2+R2) whose *timing*
decides the outcome class:

- **Early denial** (read the shot, input already held — "pre-emptive
  denial"): sprawl into a dominant clinch/front-headlock position.
- **Late denial**: a **drive** begins — attacker keeps pushing and can
  change shot direction with the stick; defender must match each
  direction change while holding denial. Matching denies outright;
  sitting still loses ground slowly.
- **No denial**: takedown completes into the ground graph.
- **Reversals** (judo throw, submission catch) sit on top with a very
  tight window and moveset requirements.

Success is scaled by **Grapple Advantage** (the red/blue bar): it sets
takedown/transition/submission speed, hence how wide the denial window
effectively is. It is earned by context — opponent whiffed a heavy
strike, back to the cage, denied a transition, landed bottom strikes,
momentum from a previous transition — and lost by throwing slow
strikes or being cornered. Shooting from open space at a fresh
opponent is the worst entry; shooting off a whiff/clinch/corner is
the best. That is a momentum/context model, not a dice roll — exactly
the dynamic layer's philosophy.

### 2.4 Ground positions, transitions, ground-and-pound

Ground edges advance (half guard → side control → mount → back),
sweep/reverse, get up, posture up, or enter submissions. Defence:
hold block + match the transition direction; fast match = denial,
extremely fast correct match = reversal. Own transitions can be
cancelled (direction then block) — fakes exist and drain the defender
who bites. Ground-and-pound is its own sub-system: postured-up strikes
(straights, hooks, elbows, body work) vs head movement, posting
against hooks, low block; reversals require a stamina setup (attacker
whiffs several, defender gains the stamina lead), with elbows as the
high-risk exception reversible by head movement alone (EA post-beta
notes).

### 2.5 Submission stages

Two generations, same skeleton — **entry → setup/struggle → finish**,
never instant:

- UFC 4: choke vs joint mini-games (wedge-over-wedge, full circle vs
  arc), attacker may strike to soften, defender may slam-escape some
  holds, submissions can chain/transition to accelerate the finish.
- UFC 5: transition-based. Entry is a grappling transition from a
  dominant position or clinch; then a positional battle where defender
  escape attempts (left/right) can be denied by reading the cue
  direction; a **submission health bar** depletes by an amount governed
  by **stamina advantage** (equal stamina ≈ small damage, guide
  reports ~20%; defender at zero stamina cannot deny → one-shot tap).
  Attacker tools: fakes (cancel to bait a denial and drain defender
  stamina), struggle (burns both pools — good only with a stamina
  lead), strikes in some holds. Counter-submissions exist as reversal
  inputs during transitions/takedowns.

Design lesson: a submission is a **staged contest over a joint/neck
constraint**, with stamina as the currency and denial reads as the
skill. In physics terms (§4): guide targets tighten a real constraint;
defender escape guides fight it; stamina sets muscle force on both
sides; tap = constraint angle/pressure past threshold sustained, or
defender chooses to tap — never a timer alone.

### 2.6 Strikes, hit reactions, knockdowns

- **Strike vulnerability**: throwing a strike raises the damage you
  take if hit mid-animation; the second striker into an animation
  wins trades. Head movement keeps you in counter range; lunges exit
  it. Feints (block-cancel) remove the vulnerability window.
- **Damage is locational and partly permanent**: head/body/leg health;
  leg damage does not recover (checked kicks damage the thrower);
  body work drains maximum stamina; cuts can end fights (doctor
  stoppage). Block damage accumulates per consecutive blocked strike;
  guard shifts by lane.
- **Health events**: rocks/staggers/knockdowns scale with damage,
  counter state and resilience tuning; repeated knockdowns before a
  KO were explicitly tuned down in UFC 5. Hit reactions (head snap,
  wobble, flail, slide) are reaction systems, not single clips —
  EA's own notes list fixing unnatural reactions on simultaneous hits.
- **Stamina**: current + maximum pools; actions cost more and hit
  softer at low current stamina; whiffing drains; combos keep the
  cost/damage of the stamina they started at; head movement/lunges
  cost stamina; body damage cuts the maximum. Stamina is the master
  modulator of speed, power, denial windows and submission damage.

---

## 3. Combination map: UFC systems into M-Endorphin

| UFC system | Contribution to the Chimera | Plugs into (vendored project / adapter) | Wiring step |
|---|---|---|---|
| Position-transition graph (clinch/ground/submission nodes+edges) | The contest structure wrestling lacks: sustained positional grappling where *where you are* gates *what you can try* | Shared behaviour model (data); authored in **OpenDMS** studio; executed by **PhySim/PhoriaSandbox** Godot runtime (XXXSL) and Rapier/Jolt browser runtime (Bannon/Top Rope) | Define graph schema (§3.1) once as solver-neutral data; seed nodes/edges from XXXSL BJJ mode (U1) + GrappleMap (U2); each edge binds a dynamic-move guide id |
| Clinch sub-graph + fluid entry/exit | Close-range control with footwork: tie-ups, advance, trips, knees, break — the bridge between striking and grappling | **PhySim** runtime grabbing (two-hand grips) + **PhoriaSandbox** active ragdoll balance; HFF grab layer underneath | Tie-up = grip constraints on neck/arm targets from real guide data (2K tie-up clips, anim26_20 roles include tie-ups per Lane E); advance/break = guide swaps, grips never teleport |
| Takedown entries + sprawl/drive denial | Shot vs sprawl as a timed, directional, momentum contest; drive = sustained pushing match | Dynamic move layer guides (2K takedown/sprawl-adjacent clips first) + **OpenDMS** authoring of denial windows; Euphoria-style brace/stagger behaviours from **ReEndorphin**/Endorphin LE reference | Entry guide carries denial window + drive phase; defender input spawns sprawl guide (hips back, hands on head/shoulders — cf. MOVE_CREATION_SYSTEM spear counter); outcome from physics + grapple advantage, not a success roll |
| Ground positions + transitions + reversals | Top/bottom control, passing, sweeps, get-ups — sustained two-body contact, the hardest physics case | **PhoriaSandbox** muscular keys (position hold poses) + **PhySim** per-bone control; OpenDMS bake for clip slots | Position node = paired guide pose + contact constraint set + allowed strikes; transition edge = dynamic guide; reversal = defender guide winning the constraint fight inside its window |
| Ground-and-pound + bottom defence | Postured striking vs head movement/posting; stamina-gated reversals | Strike guides (2K/Tekken strike data) + sell/reaction behaviours; **OpenDMS** tuning | Posture-up node unlocks strike edges; defender head-movement guide + post constraint; reversal edge unlocks only with stamina lead or vs elbow-class strikes (EA rule, §2.4) |
| Submission stages (§4) | Staged joint/choke contest: entry, struggle, denial reads, finish | Guide data from 2K submission clips (§1.2); constraint solving in PhySim/Phoria (Godot) + Rapier/Jolt (browser); behaviour reference ReEndorphin | §4 stage machine; tap from sustained constraint threshold + stamina, checked on video against source clip |
| Grapple advantage | Context momentum meter: whiffs, cage/ropes position, denials and chains change transition speed/window width | Shared behaviour model; HUD in each adapter (XXXSL/Bannon) | Compute from fight context events (§3.2); scales guide playback rate + muscle force + denial window; never a hidden dice roll — show it like UFC does |
| Strike vulnerability + locational damage + knockdowns | Counter logic, leg/body/head consequences, rocks/KDs as reaction states | Sell/behaviour layer (Euphoria vocabulary via ReEndorphin reference, OpenDMS authoring); damage data from 2K CAMMoveData damage index (2,136 rows, Lane E) | Vulnerability window = guide phase data; damage feeds §5 modulation; knockdown = balance behaviour failure threshold, get-up = graph edge back to standing |
| Stamina (current/max) + damage modulation | The master tempo resource tying striking, grappling and submissions together | Shared behaviour model; per-adapter HUD | §5: stamina/damage scale muscle force, guide rate, denial windows, submission pressure — same numbers in studio and runtime |
| Cage/octagon positioning (context only) | Back-to-fence changes grapple advantage and takedown defence; wall-walk get-ups | Arena physics (2K ring/ropes data held; cage = fetch job U6 if ever wanted) | Treat ropes/cage as contact bodies in the same solver; position context feeds grapple advantage; no octagon asset held or claimed |

### 3.1 Position-transition graph design (feeding the dynamic move layer)

Solver-neutral data, one graph file, shared by studio and runtimes:

```jsonc
// node = position (stable control state)
{ "node_id": "mount_top",            // plain name; source-labelled
  "source": "XXXSL BJJ mode | GrappleMap | EA UFC design (structure only)",
  "roles": ["top", "bottom"],
  "hold_guide": "guide_id",          // paired pose targets, real mocap source
  "constraints": ["hip_pin", "wrist_control_L"],  // contact/grip set
  "strikes_allowed": ["gnp_straight", "gnp_elbow"],
  "decay": null }                    // clinch nodes carry a decay timer

// edge = transition (contested dynamic move)
{ "edge_id": "mount_to_armbar",
  "from": "mount_top", "to": "armbar_setup",
  "guide": "guide_id",               // IK targets/contact/timing from real clip
  "denial": { "window_s": [0.10, 0.45], "directions": ["left","right"],
              "early": "stay", "late": "drive", "reversal_window_s": [0.10,0.22],
              "reversal_edge": "armbar_escape_to_guard" },
  "cost": { "stamina": 12, "grapple_advantage_min": -20 },
  "cancel": true,                    // fakes: cancel drains biter (EA rule)
  "momentum_chain": ["side_control_to_mount"] }  // full-speed sequences
```

Rules that keep it dynamic, not canned:

1. **Node ≠ freeze.** In a position, both bodies are live physics held
   by constraints + balance behaviours chasing the hold guide. Bottom
   player bridging, top player adjusting — constant small struggle.
2. **Edge = guide + contest.** Starting an edge starts its dynamic
   guide; defender denial input inside the window spawns the counter
   guide (sprawl, frame, hip escape). Physics + grapple advantage +
   stamina decide whether the edge completes, stalls in a drive,
   reverses, or collapses to a scramble node. No success percentage.
3. **Scramble is a real node.** Failed/denied edges land in scramble/
   clinch/guard nodes the graph names — failure is content, per vision.
4. **Grapple Assist = pathfinding.** One-input goals (get up / submit /
   ground-and-pound) pathfind the graph for casual control; Legacy =
   direct edge selection. Same graph, two control schemes — steal
   EA's accessibility answer wholesale.
5. **Every guide obeys the no-hand-tooled standard** (VISION_UFC_
   ADDITION.md): real mocap source or fetch job. Graph structure may
   be designed; move targeting may not be invented.

Seed graph (v1, from held data first): standing, single-collar clinch,
over-under clinch, sprawl/front-headlock, full guard, half guard,
side control, mount, back control, turtle, postured-up (per top
position), submission setups (armbar, triangle, guillotine, rear naked
choke, kimura — all present by name in the held 2K index, §1.2),
get-up, scramble. Edges only where a real guide exists or a fetch job
names the source.

### 3.2 Grapple advantage (context meter)

Inputs (EA-observed, §2.3): opponent whiffed heavy strike (+), denied
a transition (+), bottom strikes landed (+), momentum chain (+),
back to cage/ropes (−), threw slow strike (−), cornered (−).
Outputs: transition/guide speed multiplier, denial window width,
submission pressure rate. Displayed, always — a hidden modifier would
feel like the game cheating; EA shows the bar, so do we.

---

## 4. Submission stages as physics + guide

Stage machine per submission family (choke / joint), guides from real
clips (§1.2 first):

1. **Entry** — a normal graph edge (e.g. mount → armbar setup) with
   denial/reversal windows like any transition. Denied entry = stay
   or scramble; counter-submission reversal edges allowed here.
2. **Setup / struggle** — constraint partially applied (arm isolated,
   choke arm under chin). Attacker guide tightens toward finish
   targets; defender escape guides (roll in/out, stack, posture,
   hand-fight) push back. Defender escape attempts are directional
   and readable; attacker denial input matching the direction shuts
   the attempt and drains defender stamina (UFC 5 rule). Attacker may
   fake (cancel → bait denial → stamina drain), struggle (burn both
   pools), or strike where the position allows (UFC 4 rule).
3. **Finish** — second committed guide phase. Submission pressure =
   f(constraint angle/closure vs anatomical limit, stamina advantage,
   grapple advantage). Defender submission-health drains at that rate;
   at zero stamina the defender cannot deny and the finish is
   immediate. Tap when pressure threshold is sustained — or defender
   taps early to save the limb/round, a real player choice.
4. **Escape / slam** — successful escape guide breaks the constraint
   into a named node (guard, scramble, standing); strength-based slam
   escapes where the real move allows (guide-sourced, not invented).

Physics honesty: the joint limit is the 2K rig's real joint limit
(Lane E: decoded rig + 2K22 ragdoll limits as stand-in); an armbar
that hyperextends past it because a timer said so is hand-tooled and
banned. If the constraint cannot reach threshold against this
defender's strength/stamina/position, the submission fails like a real
one. Chokes: neck constraint closure + time, same staging.

---

## 5. Stamina / damage modulation of movement

One shared model, numbers identical in OpenDMS studio and runtimes:

- **Pools:** current stamina (fast drain/regen), maximum stamina
  (cut by body damage, hard efforts, submission struggle), locational
  health (head/body/legs; leg damage permanent within the fight,
  checked-kick reflects to thrower), submission health per attempt.
- **Movement effects (the point — not just HUD bars):**
  - Muscle force ceiling scales with current stamina → guides tracked
    slower/looser when tired; lifts fail, sprawls arrive late,
    get-ups stall halfway. Fatigue is visible in the body.
  - Guide playback rate + denial window width scale with stamina and
    grapple advantage (EA: advantage sets transition speed).
  - Leg damage → locomotion speed, shot drive force, sprawl hip
    speed, kick power down; visible limp via balance behaviour.
  - Body damage → max stamina down → everything above, sooner.
  - Head damage → reaction severity up (stagger → rock → knockdown
    thresholds), balance recovery slower, denial reads later.
  - Strike vulnerability window from guide phase data; counter hits
    inside it multiply damage and reaction (EA trade rule).
  - Combo rule: a chained sequence keeps the cost/damage of the
    stamina it started at (EA) — rewards committing fresh, punishes
    spamming tired. Whiffs drain stamina and swing grapple advantage.
- **Knockdown/get-up:** knockdown = balance behaviour overwhelmed
  (head-health + impact threshold), body goes to ground graph as
  bottom player; get-up is a contested edge, not a cutscene. Repeated
  knockdowns escalate (resilience), per EA tuning direction.

All thresholds are tuning data in the shared model, proven on video:
same takedown fresh vs gassed, same armbar at equal vs drained
stamina, leg-kicked fighter's shot vs healthy shot.

---

## 6. Fetch jobs (missing = named job, never a stopping point)

| # | Job | Named source | Licence / route note |
|---|---|---|---|
| U1 | Read XXXSL BJJ mode in full (`bjj_mode.gd/.json`, `extract_transitions.py`, HANDOFF-BJJ-MODE, COMBAT-DISCIPLINES, SPORTS-ANIMATION-MAP) + finish rate-limited MMA/submission code-search sampling; lift held graph into §3.1 schema | Owner repos (mhvnsnt/XXXSL, physics-playground-pwa) | Own material; do first — held before fetched |
| U2 | GrappleMap position/transition database (directed graph, joint coordinates per frame, MMA-applicable, no-gi) | GrappleMap project (public domain per project statement — verify on fetch) | Seed graph + schematic guide reference only; its keyframes are hand-edited schematics, **not** mocap — never an IK-guide source under the no-hand-tooled standard |
| U3 | BJJGraph dataset (133 positions / 1,025 transitions / 353 submissions, graph.json release) | github.com/diogoseca/bjjgraph | PolyForm **Noncommercial** — study/structure reference only unless licence cleared; do not vendor into a shipped build blind |
| U4 | EA UFC official controls/design pages as the structure reference set (clinch/takedown/ground/submission inputs + patch notes on stamina/denial tuning) | ea.com UFC 5 controls hub + post-beta changes (URLs §7) | Public documentation; structure reference, no assets |
| U5 | Real mocap for grappling moves the 2K bank lacks (pure BJJ sweeps/passes, leg locks, cage wrestling): check owner `video-mocap-archive` (Physique Lab library, ~418 videos, record) first, then open mocap datasets / modding-community animation packs with clear licences | Owner archive → open datasets (verify licence per pack) | No pirated EA UFC dumps; no guide without a real source clip |
| U6 | Cage/octagon + fence-interaction reference (wall-walk, fence takedown defence) only if a mode needs it | Open/modding sources, licence-checked | Not held; ring/ropes data already held covers Bannon/XXXSL |
| U7 | Open MMA game systems reference: justinbrianhwang/UFC-Game (Apache-2.0 code; unofficial, non-commercial, 2D — stamina/clinch/takedown/5 ground positions/submissions rules) | github.com/justinbrianhwang/UFC-Game | Code licence Apache-2.0 per repo; UFC marks/names not usable; rules-structure reference only |
| U8 | Submission/grappling guide extraction pass over held 2K clips (§1.2 names → CAMMoveData records → anim26 clips → guide files) | Held move bank (Lane E paths) | The critical path: turns held mocap into UFC-layer guides |

Explicitly **not** proposed: pirated EA UFC retail dumps, cracked
Frostbite extraction of UFC assets, or claiming UFC 6 internals
(benchmark only, per vision).

---

## 7. Sources (open web, read 2026-12-15)

- EA UFC 5 official controls (clinch/takedown/ground/submission inputs):
  https://www.ea.com/games/ufc/ufc-5/controls-hub/playstation-controls
- EA UFC 5 post-beta changes (stamina, GnP reversals, knockdowns, hit reactions):
  https://www.ea.com/games/ufc/ufc-5/news/ufc-5-post-beta-changes
- UFC 5 ground defence guide (denial timing classes, drive, reversals):
  https://ufc5guide.wiki/guides/ground-defense/
- UFC 5 ground offense guide (grapple advantage, momentum transitions, assist vs legacy):
  https://ufc5guide.wiki/guides/ground-offense/
- UFC 5 striking/stamina/damage guide (vulnerability, leg/body damage, combo rule):
  https://ufc5guide.wiki/guides/striking-offense/ and
  https://ufc5guide.wiki/guides/tips-and-tricks/
- UFC 5 submission guide (stages, stamina-advantage damage, fakes, struggle):
  https://ea-sports-ufc-5.wiki/progression/ea-sports-ufc-5-submission
- UFC 4 developer interviews (RPM clinch rewrite, takedown overhaul, submission mini-games, strike-in-submission, slam escapes):
  https://www.gamespot.com/articles/ea-sports-ufc-4-dev-on-the-biggest-gameplay-change/1100-6480126/
  https://www.denofgeek.com/games/ufc-4-gameplay-changes-updates/
  https://www.operationsports.com/ea-sports-ufc-4-gameplay-trailer-and-details/
- GrappleMap (public-domain grappling graph; schematic keyframes):
  https://www.gitplanet.com/project/grapplemap
- BJJGraph (PolyForm Noncommercial dataset):
  https://github.com/diogoseca/bjjgraph
- Open MMA rules reference (Apache-2.0 code, unofficial):
  https://github.com/justinbrianhwang/UFC-Game

Guide-site mechanics (ufc5guide.wiki, ea-sports-ufc-5.wiki) are
community-reported and marked unverified against EA documentation
where they go beyond the official pages; structure-level design does
not depend on their exact numbers.

## 8. Proof standard for this layer

Video, checked by eye, conditions stated: (1) same takedown denied
early (sprawl to front headlock), late (drive won/lost both ways),
and completed; (2) clinch advance → trip → side control → mount →
armbar chained live, once denied mid-chain into scramble; (3) armbar
finished at stamina advantage and escaped at equal stamina; (4) gassed
fighter's shot/sprawl visibly slower than fresh. Percentages move
only on that proof, denominators stated (graph nodes/edges with real
guides vs fetch jobs outstanding).
