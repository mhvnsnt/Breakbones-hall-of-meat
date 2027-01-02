# Breakbones bullet time / Focus — Jan 1 2027 — Muse Fringe

Owner Jan 1 22:27 CST: bullet time from "Mighty Bean", Max Payne,
Dead to Rights, GTA focus, bail/sports way, before bail, during bail,
running around, activities.

## Research exact
- "Mighty Bean" = most likely **Killer Bean** (Jeff Lew, Steam Early
  Access Jun 8 2026): **Bean Time** slows game, Dramatic Points meter,
  refill Perfect Dodge / Wrestling Finisher / vials, dive slow-mo.
  No bullet-time game literally named Mighty Bean found; Mighty Beanz
  is a GBA puzzle game, no bullet time. Owner confirm name if different.
- **Max Payne 1/2**: hourglass, full ~15s, world ~0.2x, aim real-time,
  kill refill 12%, shootdodge cost 10%, MP2 passive refill ~90s,
  efficiency deepens world 0.6x to 0.2x, hold 5s decay 15%/s.
- **Dead to Rights**: adrenaline bar, slow-mo dives any direction,
  auto-regen, block shares bar, disarm slow-mo toggle, muffled audio.
- **GTA V Franklin Driving Focus / Michael**: L3+R3 toggle, gold meter,
  refill near-miss/drift/wrong-way/top-speed, screen hue/trails,
  Special stat grows capacity 10s to 30s.

Sources: Rockstar support bullet time article; gamesavelab Max Payne
1/2 guides (checked Nov 29 2026); IGN Dead to Rights basics;
GTA Wiki Special Ability; gamebrief Killer Bean guides (checked
Dec 8 2026). Mechanics only, no commercial code/assets/names in game.
In-game name: **Focus** (not Bean Time / Bullet Time branding).

## Wired design (src/bullet-time/bulletTime.mjs, gate PASS 30)
- Contexts: run, parkour, ride, drive, beforeBail, duringBail, air,
  combat, photo. Never menus.
- Meter 100, min start 15, full = 6s real time drain, passive refill
  100/90s. Bail dive burst cost 10, works at meter >=1 (shootdodge).
- World timescale 0.35 deepening to 0.18 with efficiency chain
  (+0.4/event, hold 5s, decay 0.15/s). Player input 0.85, camera
  orbit 0.9, FOV -6, vignette 0.35, desaturate 0.25, audio pitch 0.6.
  HUD small bar/hourglass, screen never obscured (menu law).
- Refill sports way, no kills: nearMiss +6, trick +8, perfectEvade
  +10, bailStyle +12, bigBill +15, drift +4, wrongWay +3/s,
  topSpeed +2/s, marker +5, photo +4.
- Score fairness: style +25% while active, bill dollars never
  inflated, airtime scored on sim time not real time, physics sim dt
  with 240Hz substeps so outcomes do not change, only reaction time.
  Leaderboard rows carry focusUsed flag; no-focus board stays pure.
- RPG: Focus stat grows meter capacity/duration like GTA Special,
  perk tree Style branch later; story/customs share same meter rules.

## Bases pulled actual files (MIT)
bases/bullet-time/three Clock.js + LICENSE (mrdoob/three.js
631b2cba), tweenjs Tween.ts/Group.ts + LICENSE (tweenjs/tween.js
09f2a635). 5 files. Clock delta scaling + tween timeScale patterns.
Manifest 54 -> 56 projects.

## Savi wiring
Hold/toggle Focus button (suggest Caps/L3+R3 pad, key remappable),
before bail aim line, during bail pose/flail control window, run/
parkour evade, drive cornering. Proof film: run focus, before-bail
focus, during-bail dive, drive focus, meter drain/refill visible,
bill receipt unchanged, no burned labels. Publish update public.
Gaps: Spawn wiring/film not yet public; repo gate is model proof.
— Muse Fringe
