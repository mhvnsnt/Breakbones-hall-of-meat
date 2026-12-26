# How they do it — contact/collision from the actual files

Boss order 2026-12-15 20:42. Every claim below cites a held file + field.
Where files are NOT held, it says so and names the fetch — no guesses.

## PARTIAL first
GTA/FiveM collision code is **not on this machine** (inventory verified
2026-12-15: no GTA files/natives/anim dicts in any repo, FiveM code on game
disk only — `m-endorphin-bulk/src/docs__HELD_MATERIAL_INVENTORY.md`). The 2K
ragdoll capsule file (22 bodies/59 capsules, 2K22) is decoded in the
Bannon-game repo, not local; the 2K26 version is bakedfile01-only. So the
fix below is built from held 2K26 placement/contact data + measured source
spacing. GTA capsules and ragdoll radii are exact fetch jobs, not invented.

## How WWE 2K26 does it (held files)

1. **The victim's placement is authored per frame in the attacker's clip.**
   `k26-opponent-tracks.json` (source field: "AnimIT 2K26 source clips —
   J_Opponent FK + VIC J_Hips height"): each key gives victim root offset
   `p` [forward, up, left] in the attacker-anchor frame + `yaw` facing delta.
   28 tracks held (11 lift, 11 deliver, 5 full, 1 carry), 3,352 keys.
   Dock median `dockMedianJ = [0.759, 0, -0.032]` m. Conventions field:
   "the capture starts 1.28 m apart; the engine starts docked" and blends
   the track in over the first 25% of the lift. Measured offset across all
   keys: median 0.936 m, p10 0.429, p90 1.991.
   → Bodies don't clip because the receiver is never simulated into place
   during a paired move: his root follows the authored J_Opponent track
   every frame, and both clips were captured/authored in that shared space.
2. **Contact moments are authored in move data, not detected.**
   `k26-contact-timing.json` conventions: strikes carry `contactPhase`
   (engine writes it into `__authoredHits`); grapples carry `releasePhase`
   = phase where "the victim is released into the ragdoll (the clip impact
   moment)". Held locally: 5 strikes + 11 grapples (Powerbomb, Chokeslam,
   Suplex 8, German Suplex 7…). Reaction/ragdoll starts at the authored
   impact frame — not when a distance check happens to trip.
3. **Paired alignment is exact when done their way.** Inventory row
   "2K grapple/contact/paired alignment": attacker clip `J_Opponent` =
   receiver placement, verified 0.0 cm/frame on motions 50161 + 15409/4022;
   976 moves carry J_Opponent p-track, 679 offset baked into root tracks,
   33 neither. Receiver root = attacker root + J_Opponent − first-frame value.
4. **Body scale from the held skeletons:** shoulder width ~0.331 m, hip
   width 0.214 m, torso ~0.334 m (measured 11 paired guides).
5. **Source spacing at contact (measured):** boss-confirmed-correct
   Clothesline 14 keeps minimum body-segment distance **0.102 m** at contact
   (pelvis separation 0.618 m). That is what colliding-not-clipping measures
   like in the source data.

## How GTA / FiveM does it
**Not held — cannot cite code we don't have.** Inventory: no GTA/FiveM files
in 198 repos or local dirs; FiveM match code exists only on the game disk
(Dec 7 audit record). Endorphin LE behaviours (95 files) were held locally
Dec 15 per inventory but the tree is not present on this machine now
(swept). Fetch list in HANDOFF.md. Nothing about GTA capsules is claimed
until those files land.

## What we were doing wrong (measured)
- **Frame-0-only placement:** our guides place the defender from
  J_Opponent frame 0 + yaw, then let both clips run. 2K re-places the
  victim **every frame** from the J_Opponent track. Frame-0 placement
  drifts: Spear 4 skeleton lines cross (min segment distance **0.007 m**,
  26 frames below 0.05 m, overlap depth 0.095 m vs source floor).
- **Mirror correction:** Suplex 1 defender mirrored across attacker —
  separation balloons to 3.433 m, min segment 0.007 m. Trajectory distorted.
- **Center-distance gates:** pelvis separation at Spear contact reads
  0.911 m ("fine") while limbs already cross the torso. Centers lie;
  segment distance tells the truth.
- **Push-apart correction does not fix it (tested):** pushing defender
  along separation axis needed up to 0.80 m and still left 8 clipping
  frames. Clipping is a placement/trajectory error, not a spacing offset.
  The source fix is per-frame J_Opponent placement, full stop.

## The fix pulled in
`collision.py` + `parameters.json` (every value sourced):
- Collision gate: min body-segment distance ≥ **0.102 m** source floor
  during contact; <0.05 m sustained = clipping FAIL/quarantine.
- Placement rule for re-extraction: per-frame J_Opponent track (victim
  root = attacker root + J_Opponent − frame0), dock blend first 25%,
  authored contact/release phase triggers reaction.
- Applied: Clothesline 14 PASS unchanged (0.102→0.103, max push 0.005 m);
  Spear 4 FAIL_CLIPPING before and after push (0.007 m, 26→8 bad frames) —
  quarantined for per-frame J_Opponent re-extraction, not patched over;
  Suplex 1 FAIL (0.007 m, sep max 3.433 m) — same quarantine.
  Spear-heavy inherits Spear 4 guide, same verdict until re-extracted.
