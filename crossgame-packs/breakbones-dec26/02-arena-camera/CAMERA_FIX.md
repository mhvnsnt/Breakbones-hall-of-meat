# XXXSL camera fix — Street League Football framing (Dec 24, 2026)

Signed: Muse Fringe. Board ~45% / models ~4% (unchanged; no visual proof run yet).

Owner Dec 24 09:12 CST, on `coldboot_hub_match_final_hub.mp4`:
"Alright this is starting to look better it's just not too good um with the
um camera angle. And it's it needs that from like street league football.
It needs everything from street league football."

Status: **code implemented in place, NOT eye-proven.** RAM was ~0.8–1.4 GB
available all lane; Godot was not run (gates: >=4.5 GB hub/match, >=2.5 GiB
captures; gates not lowered, nobody killed). Proof is queued below.

## Root causes found in the actual code

- Hub (`league/hub_world/hub_world.gd`, main scene): follow cam local
  `(0, 4.2, 9.5)`, pitch -0.35 rad, FOV 55 — 10.4 m from a 1.7 m player,
  player ≈16% of frame height, road filling the foreground. Spawn also
  faced the doors (+Z), guests behind camera.
- Match (`league/team_battle/team_battle.gd` Route Battle): camera end-on
  down the field length at `(0, 6, 21)` FOV 55, drift target
  `(mid.x*0.35, 6, clamp(mid.z+9, 12, 21))`, look `(mid.x*0.5, 0.8, mid.z-2)`,
  fixed 0.04 lerp. Field (30x44 plane, runner z 13 -> -16) collapsed to a
  trapezoid, girls ≈9% of frame height, and the near-black sky ground
  colours (`ground_bottom 0.03,0.04,0.03`) read as huge black letterbox
  bars. There is no letterbox/viewport code: project stretch is
  `canvas_items`/`expand`, runner records 960x540 — the "bars" were void.
- Name labels were hidden exactly when a real body was fielded
  (`visible = not has_model`).
- Coldboot driver (`tests/coldboot_driver.gd`) has **no camera overrides**;
  it only drives input/clicks and captures. All framing was game code.
- No ball mesh exists in the match (attacker is the ball carrier in data
  only). Not faked with a procedural sphere — owed as a real asset item.

## Changes (5 files, backups in `backup-before/`, full diff `camera_fix.patch`)

`siren_league_game` is not a git repo locally, so backup-before + patch are
the diff record. Nothing else in the tree was touched.

### 1. `league/hub_world/hub_world.gd` — hub + hub-return
- Before: offset `(0,4.2,9.5)`, pitch `-0.35`, FOV 55, yaw lerp
  `1-pow(0.001,delta)`, spawn facing doors, camera unnamed child fetched
  via `get_child(0)`.
- After: `CAM_OFFSET=(0.62,1.95,4.6)` over-shoulder, `CAM_PITCH=-0.16`,
  `CAM_FOV=50` (sprint kick to 54, smoothed), near 0.08 / far 400, yaw
  lerp softened to `1-pow(0.01,delta)`, spawn/return faces plaza guests
  (`rotation.y=PI`, `_cam_yaw=PI`, no opening swing), stored `_cam`
  (`HubCam`) used by proof cams; `_proof()` walk restore uses the same
  constants. Player ≈37% of frame height, guests/gates readable ahead.
- Clipping: hub has no solid wall colliders (ground StaticBody only; door
  furniture is mesh-only), 4.6 m arm at 1.95 m cannot clip player/ground.
- Guest/walker roots named `HubGuest_*` / `HubWalker_*` (see §5).

### 2. `league/team_battle/team_battle.gd` — match, menu, final
- Before: end-on `(0,6,21)` FOV 55 (above).
- After: sideline broadcast from +X, field length left-to-right, runner
  attacks screen-right (-Z). `_update_camera(delta)`:
  - focus = attacker*0.62 + defender*0.38 + velocity lead
    (`_atk_vel*0.45`, clamped 2.2 m) — ball carrier weighted, run
    direction gets screen room;
  - dolly `dist = clamp(7.8 + separation*0.38, 9.0, 13.5)`;
  - `height = 3.2 + dist*0.22` (~21–25° broadcast pitch);
  - camera `(focus.x+dist, height, focus.z-1.2)`, look
    `(focus.x, 0.95, focus.z)`, FOV 50, near 0.1 / far 160;
  - frame-rate-independent smoothing `1-exp(-3.0*delta)` position,
    `1-exp(-4.5*delta)` look (was fixed 0.04/frame);
  - broadcast cut: `_cam_snap` set in `_begin_rep()`, no cross-field sweep;
  - final panel: `dist += 3.5` pullback, same follow, HUD/panel untouched;
  - menu framing: `(16.5,6.8,1.8)` looking at `(0,0.95,3)` — same
    broadcast side as play.
  - Player height fraction: setup (sep ~15) ~13.5%, mid (sep 8) ~17%,
    contact (sep <=4) ~20% — vs ~9% before. Both girls stay in frame at
    setup (visible width at dist 13.5/FOV 50 ≈ 22 m > separation+margin).
- Void/letterbox kill: 190x190 surround apron (dark green, y=-0.04) under
  the field, sky ground colours lifted (`ground_bottom 0.09,0.16,0.11`,
  `ground_horizon 0.36,0.44,0.38`, horizon/top brightened), white
  sidelines at x=±15 added (steering clamp is ±13).
- Names: Label3D always visible, `pixel_size 0.008 -> 0.005`. HUD score/
  rep/pairing/force/log/press button/final panel code untouched.
- **Controls remapped screen-relative** (`_steer_world`): side-on camera
  rotates screen axes 90°, so D = downfield (-Z, screen-right),
  W = away from camera (-X, screen-up), A = +Z, S = toward camera (+X).
  Applies to human attacker and defender. AI movement unchanged.

### 3. `league/mascot_fight/mascot_fight.gd` — inherits team_battle
- Brawl camera was the same old end-on drift; now same sideline broadcast
  (focus = mascot midpoint, `dist=clamp(8.6+sep*0.42, 9, 15)`), and
  `_end_mascot_fight()` sets `_cam_snap` to cut back to the frozen rep.

### 4. `tests/coldboot_driver.gd` — driver input follows the remap
- `_drive()` now presses in screen space: need +X -> `p1_down`,
  -X -> `p1_up`, +Z -> `p1_left`, -Z -> `p1_right`. Hub walk legs
  unchanged (hub input is world-axis; driver already steers east by
  `p1_right`). No other driver behaviour changed.

### 5. Guest count found=4 vs 3 — FIXED (test-side)
- Cause: `tests/hub_eye_driver.gd` counted every mesh named
  "Genesis 8 Female Mesh"; the walker (gymbo-fantasy) carries the same
  mesh name as the 3 guests (arzu/nanami/anemi).
- Fix: hub roots named `HubGuest_*`/`HubWalker_*` in `hub_world.gd`;
  driver counts only meshes under a `HubGuest_` ancestor. Expected next
  hub-eye run: `found=3`, guest shader/grey checks x3 (runner script
  already expects exactly that).

### 6. Hub-return bare/pale clothing — inspected, NOT fixed here (named)
- Evidence: `cb_07_back_hub.png` player renders bare/pale with blown-out
  hip morphs, guest arzu also bare/pale; but `match_final_quiet.log`
  shows on BOTH hub entries `player attire ok=true`, Alexa 9 pieces
  visible, grey-clay PASS. So attire attaches and reports visible yet
  does not render on return — a cache/duplicate/morph interaction, not a
  camera or spawn-order issue this lane can safely guess-fix.
- Exact locations for the clothing lane: driver clears the model cache
  before BACK TO HUB (`tests/coldboot_driver.gd` `_clear_model_cache()`
  in the final-panel leg), hub `_ready()` clears again
  (`hub_world.gd` `ModelLoaderLib.clear_cache()`), then `_build_player()`
  order is load -> `AuthoredMorphsLib.apply_for_path` ->
  `AttireSpawnLib.attach_attire` -> created-player -> Alive -> grey gate;
  suspect shared-resource state in `league/systems/model_loader.gd`
  (`_cache` duplicate path ~line 130, `clear_cache()` line 38) and/or
  `league/systems/attire_spawn.gd` attach-to-skeleton on a duplicated
  template. Next action: quiet-window A/B (return with vs without the
  driver's pre-BACK cache clear), then fix in model_loader/attire_spawn.
  Do not claim dressed-on-return until cb_07-equivalent frame shows it.

## Validation done (no Godot run)
- Backups taken before edits; `camera_fix.patch` (388 lines) generated
  from them; diff re-read end to end.
- Grep consistency: all new symbols defined/used (`CAM_OFFSET`, `CAM_FOV`,
  `_update_camera`, `_steer_world`, `HubGuest_`), no remaining
  `(0,4.2,9.5)`/`(0,6,21)` live camera in hub/match (legacy
  `league/island/island.gd` and `league/sports/basketball.gd` still carry
  the old rig — not in this loop, audit owed, see below).
- Bracket/paren/brace balance zero-delta on all 5 edited files; framing
  fractions computed from the parameters above.
- GDScript parse check NOT run: no gdparse/gdtoolkit on the VM and a
  Godot `--check-only` would load the project/autoloads against the RAM
  gate. First quiet run must watch for parse errors in the log.

## Risks
- Spawn facing change: hub driver walks by world-axis input, unaffected;
  locker leg likewise. Human first frame now faces guests/plaza.
- Steering remap is a real control change (necessary for side-on);
  anyone muscle-memoried to end-on WASD will feel it — it is now
  screen-true, which is the Street League standard.
- Setup framing still ~13.5% player height (both girls must fit); if the
  owner wants bigger, next step is focus purely on carrier + defender
  edge indicator, not a wider FOV.
- Mascot brawl camera unproven; mascots enter from x=±14.5, camera side
  mascot may cross close to camera on entry.
- Label3D names always on could clutter at contact; pixel_size reduced.

## Queued proof for the quiet runner (do not lower gates)
1. Full loop rerun, gate MemAvailable >=4.5 GB + no other Godot:
   `FORCE=1 ~/workspace/xxxsl-coldboot-dec19/run_match_final_quiet.sh`
   (marker exists from Dec 24 07:57 UTC run, hence FORCE=1). Judge:
   hub spawn/return player big + guests in frame; match side-on, both
   girls readable, carrier followed with lead; final panel over pulled-
   back field, no black bars; BACK TO HUB returns; log PASS lines +
   no parse errors. Eye-check cb_01/02/05/06/07 + video frames before
   claiming anything to the owner.
2. Hub eye rerun (full hub, its own gate in the script):
   `~/workspace/xxxsl-coldboot-dec19/run_hub_eye_quiet.sh` — expect
   `found=3` now; also re-shoots dressed player/guest close-ups.
3. If parse/runtime errors appear, fix from log first; do not re-tune
   framing blind.

## Owed beyond this lane
- Visual proof above; owner verdict on the new angle.
- Hub-return bare/pale clothing (§6) — clothing/cache lane.
- Real ball asset in carrier's hands (Street League "everything");
  current match has no ball mesh at all.
- Same camera audit for basketball/soccer/island-legacy rigs
  (still `(0,4.2,9.5)` FOV 55) when those modes get their pass.
- Landing: `siren_league_game` is not a git repo locally; these edits +
  this file + patch need the usual repo landing by the owning lane.

— Muse Fringe
