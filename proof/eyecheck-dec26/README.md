# Breakbones eye-check proof — Dec 26, 2026 (Muse Fringe)

Headless Chromium (chrome-headless-shell, SwiftShader WebGL2) against the
vite production build, served locally. Sequence: menu (Hall of Meat) ->
Downtown Street Plaza drop-in -> skate push -> ollie -> bail + spread-eagle
flail -> meat card -> pogo -> unicycle -> chair/cage/pins teleports.
Capture-only relief: shadows/transmission disabled via scene traverse after
drop-in (2048 shadow map at ~0.1 fps on shared CPU starved React/physics);
the shipped game keeps full shadows. Stills lag live state by a few
compositor frames under SwiftShader; state lines in capture-log.txt are the
ground truth per step. Video is screencast frames at 8 fps (normal-speed
playback of the captured frames; NOT device proof — owner device test owed).

- breakbones-eyecheck.mp4 — 854x480, 8 fps, 57 frames, 7.125 s
- contact-sheet.jpg, stills/ (incl. zoom-skate-rider, zoom-unicycle-pedal)
- capture-log.txt — per-step vehicle/pos/vel/pedal/balance/bill state
- sound-routing.txt — skate motor=0, pop skate-only, motorRev cart-only,
  near-miss whoosh fires fast+close, never on contact/slow
- gates.txt — wave1 9/9 + wave2 7/7 + wave3 10/10 = 26/26
- capture.mjs — CDP capture driver

## Defects found by eye-check, fixed same session
1. Rider INVISIBLE (board/pogo/unicycle rode alone): skinned meshes at group
   origin were frustum-culled while bones carried the body metres away.
   Fix: frustumCulled=false on character meshes (characterModel.ts).
2. Picking a spot rebuilt the ENTIRE scene (activeSpot effect dependency):
   multi-second hitch, drop-in respawn raced the rebuild and could land back
   at the crane. Fix: live activeSpotRef, effect runs once, chair/cage/pin
   arena swap in-loop (GameCanvas.tsx).
3. HUD React state set every frame (meat card + wave2 HUD + stats),
   re-rendering the whole App tree at render rate. Fix: 10 Hz throttle.

## Named, not fixed here
- Plain `npm ci` fails peer resolution (esbuild ^0.25 pin vs vite 8.4
  peer ^0.27||^0.28); build used `npm ci --legacy-peer-deps`. Lockfile regen
  churns ~600 deletions, so it was not landed under zero-deletion rule.
- Camera sits high/far; rider reads small. Menu mode cards reuse
  screenshot-in-screenshot art (pogo card shows parkour image).
- Prop close-ups (chair/cage/pins) are small in frame under capture lag;
  chair + pins visible in stills, cage not clearly framed. Device check owed.
- Hospital bill stayed $0 in HUD while bail score/bill state rose
  (bill 56,500 in state, $0 on card) — check on device.
