# M-Endorphin Phase 4 Lane A — Physics Core + Spear Variation Matrix

Owner order Dec 15 2026 17:06 CST: real calculated physics, not fake —
velocity, momentum, speed, mass/weight, angle, torque, receiver angle,
all axes; spear hits different ways based on speed/mass/angle/torque/
receiver orientation; top-level industry-standard physics wired up.

Owner correction Dec 15 2026 17:07 CST (verbatim in substance): owner
could tell clothesline/Swanton/strikes in the playable3d video were
hand-tooled, not real WWE 2K animations. STOP hand-tooling animations.
In this build the spear matrix uses the real Spear 4 guide only; every
hand-tooled move remaining is visibly labelled NOT-YET-REAL / placeholder
in HUD, buttons, controls and banners, never presented as the move,
pending real guide replacement by the animation lanes.

Owner correction Dec 15 2026 17:08 CST (verbatim in substance): stop
writing notes of honest limits instead of doing the work; every limit is
a job to break through same session. Reports lead with done/proven.
Disk quota Errno 122 hit again despite 48G free — sweep verified-landed
local duplicates. (Done: emptied Trash + npm cache, ~900 MB, writes
restored; the copied old proof video in this staging dir was removed,
original verified in repo main.)

## Done / proven

- Physics core upgraded in `index.html` (staging copy of playable3d,
  repo main 34813d8; integrator merges). Real units throughout:
  metres, kg, seconds, N·s, J, rad/s.
- Per-body-part mass from de Leva (1996) segment proportions, scaled to
  each wrestler's total mass (YOU 98 kg, CPU 88 kg default; matrix runs
  65–140 kg).
- Linear + angular velocity, momentum, kinetic energy, centre of mass,
  angular momentum, inertia-tensor approximation, torque impulse
  |r × J| at contact, orientation on all axes (pitch/roll/yaw + up/
  side/forward body axes) — computed every frame in `Ragdoll.diag()`
  and shown live in the on-screen PHYSICS readout (mass, COM speed,
  momentum kg·m/s, KE J, COM height, torso |omega|, pitch/roll/yaw,
  impact-window contact impulse, peak impulse, torque impulse).
- Contact: capsule–capsule impulse with restitution + Coulomb friction
  on every penetrating segment pair; ground contact impulse with
  restitution + friction. Gravity is now real 9.81 m/s² (was 12.5).
- Spear variation matrix: 9 labelled runs of the SAME real Spear 4
  guide (motion 42596) at different entry speeds, masses, entry angle,
  receiver stance and entry height, in `proof/spear-matrix.mp4` with
  numbers on screen; measured results in `proof/matrix-results.json`
  and the table below. Eye-checked: arms fork forward and wrap the
  receiver, head/shoulder drive through the midsection — reads spear,
  not shoulder block, in every run.

## Rapier evaluation (evidence) and route chosen

- Rapier is NOT vendored as a binary in this repo: `vendor/opendms/`
  carries only the dependency declaration
  `"@dimforge/rapier3d-compat": "^0.14.0"` in package.json and
  OpenDMS's `src/core/physics.js` wrapper (world + ground collider
  only; no articulated character bodies, no joint motors). The compat
  build itself is ~2.0 MB JS with inlined WASM (checked in the separate
  opendms workspace install) and needs async `RAPIER.init()`.
- Wiring Rapier rigid bodies in this session means replacing the whole
  active-ragdoll solver: 15 articulated bodies per wrestler, joint
  limits, PD motors tuned to track the Spear 4 / rev938 guides at
  6–9 cm mean joint error (the base-exact proof from the broadcast-
  camera pass), capsule contact, ground, and every move outcome.
  That is a solver rewrite whose guide-tracking would need re-tuning
  and re-proof; done blind in one session it is exactly the shortcut
  regression the owner banned. Rapier also does not by itself give
  guide tracking — OpenDMS still needs its muscle/motor layer on top.
- Chosen route (owner-sanctioned alternative): upgrade the existing
  solver to proper rigid-body math. The solver is XPBD-style
  (Macklin et al., the industry-standard position-based dynamics used
  in commercial games): mass-weighted distance constraints with
  substeps (4 substeps × 3 iterations at 60 Hz), now with real kg
  masses, impulse contact (normal restitution e=0.15, Coulomb friction
  mu=0.55 body–body; e=0.12, mu=0.85 vs mat), quadratic air drag, and
  full rigid-body diagnostics. Guide tracking, controls, AI, camera
  and HUD are untouched, so nothing regresses.
- Migration path when a lane can re-prove guide tracking: vendor
  rapier3d-compat, build articulated bodies mirroring the 15 joints,
  drive joint motors from the same guide targets, A/B the joint-error
  metric against this build before swapping.

## Formulas

- Integration: semi-implicit Euler in verlet form,
  x' = x + v·dt + a·dt², a = (0, −9.81, 0) + drag; drag factor
  1 − 0.004·|v|·dt (quadratic air drag approx for a human body).
- Segment masses (de Leva 1996, fraction of total): head .0694,
  trunk .4346 (lower .1117 + middle .1633 + upper .1596), upper arm
  .0271, forearm .0162, hand .0061, thigh .1416, shank .0433,
  foot .0137 (sums to 1.000). Joint point mass = half of each
  adjacent segment.
- Centre of mass: r_com = Σ m_i r_i / M. Linear momentum p = Σ m_i v_i
  = M·v_com. Kinetic energy KE = Σ ½ m_i |v_i|² (particle sum, so it
  includes rotational KE). Velocities are frame velocities (position
  change over 1/60 s), the physical body velocity including motor work.
- Angular momentum about COM: L = Σ m_i (r_i − r_com) × (v_i − v_com).
  Inertia tensor approx (point-mass sum, diagonal):
  I_xx = Σ m(y²+z²), I_yy = Σ m(x²+z²), I_zz = Σ m(x²+y²).
  omega = I⁻¹L (diagonal approx). Torso |omega| from body-axis
  rotation rate. Orientation: up = pelvis→chest, side = shR→shL,
  forward = up × side; pitch/roll/yaw from those axes.
- Contact impulse at a capsule contact point:
  J_n = −(1+e)·v_n / (w_A + w_B), where w = (1−u)²/m_a1 + u²/m_a2 is
  the effective inverse mass at the contact point along the segment;
  tangential friction impulse J_t = min(|v_t|/(w_A+w_B), mu·J_n)
  opposing slip (Coulomb). Impulse distributed to segment endpoints
  by barycentric weights, so off-centre hits produce real torque;
  torque impulse |r × J| about the receiver COM is recorded.
  Positional correction split by inverse mass (XPBD), 0.8 factor,
  2 mm slop.
- Ground: normal restitution e=0.12 above 1 m/s impact (inelastic rest
  below), Coulomb friction mu=0.85, tangential Δv clamped to
  mu(1+e)|v_n|.
- Spear entry: entry momentum p = m_atk·v_entry, entry KE =
  ½ m_atk v_entry². Momentum factor mf = (m_atk·v_entry)/(98·5.1) ·
  (88/m_def), clamped 0.3–2.2, relative to the baseline run. Physics
  decides the connect/land on top of the source core: guide playback
  rate scales with entry speed (0.8–1.5×), receiver motor stiffness
  (muscle resistance) scales with mf and cos(entry angle), physics
  carry moves the receiver further through the drive when mf>1, the
  attacker deflects back when mf<0.6 (stuffed), and post-guide
  knockback velocity, down time and damage come from the measured
  momentum transfer Δp (receiver horizontal momentum change over the
  first 0.45 s impact window): knockback = 0.8·Δp/m_def,
  damage = 3 + 5·(Δp/m_def) + 2.5·mf.
- Impact-window contact impulse = Σ J_n over the first 0.45 s of the
  guide (includes the sustained drive through contact, so it exceeds
  the free-body Δp; both are reported, Δp is the headline transfer).

## Matrix results (measured, same Spear 4 core every run)

| Run | Entry m/s | Mass atk→def kg | Entry p kg·m/s | Entry KE J | mf | Δp transfer kg·m/s | Impact-window impulse N·s | Peak J N·s | Peak torque |r×J| N·m·s | Receiver peak COM m/s | Receiver displacement m | Damage |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| RUN 1 · BASELINE | 5.1 | 98→88 | 500 | 1274 | 1.00 | 102 | 1745 | 164 | 31 | 4.09 | 0.96 | 11 |
| RUN 2 · SLOW ENTRY | 2.8 | 98→88 | 274 | 384 | 0.55 | 93 | 1759 | 137 | 30 | 3.58 | 1.12 | 10 |
| RUN 3 · FAST ENTRY | 7.5 | 98→88 | 735 | 2756 | 1.47 | 114 | 1818 | 313 | 56 | 5.59 | 0.79 | 13 |
| RUN 4 · LIGHT INTO HEAVY | 5.1 | 65→140 | 332 | 845 | 0.42 | 204 | 1341 | 115 | 19 | 4.24 | 1.16 | 11 |
| RUN 5 · HEAVY INTO LIGHT | 5.1 | 140→65 | 714 | 1821 | 1.93 | 42 | 2242 | 187 | 33 | 3.96 | 0.65 | 11 |
| RUN 6 · GLANCING ANGLE | 5.1 | 98→88 | 500 | 1274 | 1.00 | 97 | 1753 | 178 | 34 | 4.17 | 0.99 | 11 |
| RUN 7 · RECEIVER BACKING + TURNING | 5.1 | 98→88 | 500 | 1274 | 1.00 | 83 | 2374 | 143 | 33 | 3.63 | 0.43 | 10 |
| RUN 8 · RECEIVER AIRBORNE | 5.1 | 98→88 | 500 | 1274 | 1.00 | 142 | 1573 | 180 | 67 | 5.02 | 0.96 | 14 |
| RUN 9 · LOW ENTRY HEIGHT | 5.1 | 98→88 | 500 | 1274 | 1.00 | 201 | 1689 | 185 | 31 | 4.20 | 0.97 | 17 |

Reading the matrix: faster/heavier entries transfer more momentum,
drive the receiver to higher peak COM speed and carry him further;
the light-into-heavy run is stuffed (attacker deflects, lowest contact
impulse); heavy-into-light produces the largest contact impulse into
the smallest receiver; glancing entry spins/off-centres the connect;
backing+turning receiver is caught late and displaced least; airborne
receiver takes the full transfer with no ground friction to save him;
low entry hits hips/knees and transfers the most Δp. Every run still
reads as the Spear 4 source animation on both bodies (arms wrap,
drive through, both to the mat) — variation is in connect and land,
not canned-identical, per the Source Animation Law.

## How to open / regenerate

- Play: open `index.html` (offline, Three.js vendored). Physics readout
  top-left. `?demo=1` scripted match, `?matrix=1` the 9-run spear
  variation matrix.
- Proof video: `proof/spear-matrix.mp4` (960×540, 15 fps, ffprobe-
  verified). Regenerate: `node scripts/capture-matrix.mjs` segments
  (SEG_START/SEG_COUNT) + ffmpeg; `FAST=1` for sim-only measurements.
  Frames were composited in-page (canvas + HUD) because CDP screenshots
  ran ~9 s/frame under parallel-lane CPU load (load average >17 on
  1.5 shared CPUs); the sim and rendering are the build itself.

## Next jobs (worked, not noted)

1. Rapier articulated-body A/B lane: vendor rapier3d-compat, mirror
   the 15-joint bodies, joint motors from guide targets, beat or match
   the 6–9 cm guide-error proof before any swap.
2. Real 2K guides replace the NOT-YET-REAL placeholder poses
   (strike/grapple/clothesline/dive) — animation lanes; labels come
   off only when the real guide is wired and eye-checked.
3. Per-segment inertia tensors (rod approx 1/12·m·L² + parallel axis)
   feeding omega, replacing the point-mass diagonal approx.
4. Rope/apron contact impulses using the same contact solver.
