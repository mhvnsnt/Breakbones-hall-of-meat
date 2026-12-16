# HANDOFF — Breakbones: Hall of Meat

**Last updated: 2026-12-12.** Repo `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC), main head `a1acad8` (upgraded build + BASE_MAP landed). Read `BASE_MAP.md` and `BUILD_REPORT.md` next.

## NO NERD QUESTIONS — HANDLE IT (boss's order, 2026-12-12)
Never talk to the boss about PRs/merges/branches/main or hosting/build plumbing. Decide it ourselves the best industry-standard way, do it, report only the plain-words result (playable phone link, what changed in the game). Technical either/ors that top commercial practice answers are ours, not his. Only real game decisions go to him: what leads, look/feel, characters, spots, modes, money.

## What the game is
Free-flow physics stunt sandbox: skate host layer + Hall of Meat crash layer (13 bail poses, flips, grabs, X-ray injury scoring, hospital bill), parkour on foot, vehicle bail/windshield ejection. Real GLB characters with full per-bone ragdoll driving: Laura Matsuda, Karlach. Modes: Skateboard / On Foot / Vehicle; Bikes to build (below).

## Boss's locked calls (2026-12-12)
1. **All realism routes mixed: Lyra first, then FiveM and the rest added on top.** Lyra build lives on the boss's PC (Unreal is tens of GB; this VM cannot host it); this machine preps engine-free packages (FBX, pose/scoring data, spot specs).
2. **Spot order: 1) parkour rooftops, 2) skate plaza, 3) vehicle highway** — each top-level industry standard.
3. **Characters: Laura + Karlach to start + creation-suite/customization slot**; more added as we go. (Day of the Dead Baker banned/removed by boss order 2026-12-14 — never re-add.)
4. **Bikes: build now on our own physics, industry-standard way — do not wait for RustRepublic.**
5. **Playable on his phone in the web browser** via an internet link (GitHub Pages). No app store / APK unless he asks.

## State
- DONE: workshop docs, upgraded web build (proven on screen 2026-12-04), BASE_MAP, law pack — all in repo. Nothing held hostage on disk.
- IN FLIGHT: phone-playable hosting (Pages), Lyra prep packages, bike mode on own physics, parkour-rooftops-first spot work.
- Housekeeping we handle ourselves (never ask the boss): old docs PRs #1/#2 (merge #1 sourcing rule if clean; close #2 as superseded by merged pull-in-first law), CI + no-deletion guard, README, checksum manifest, peer-conflict fix.

## Standing rules
Pull-in-first; right-first-time; no footnote confessions; add-only; browser-route repo writes; run real gates before claiming; proof on screen (video for motion); originals read-only, work on copies; $0 checkouts fine, real spend needs his OK.

<!-- STANDING-RULES-2026-12-16 -->
## Standing rules (owner, 2026-12-16 — correct by default, never make him repeat these)

- 2D IS 2D, 3D IS 3D LAW (user, 2026-12-16): across all show/cartoon/anime repos, 2D and 3D versions stay separate unless he merges them. Some shows are 2D-only, some 3D-only, some (e.g. Cape Jones) have both. 2D means real 2D animation: drawings, Grease Pencil rigs, generated images/frames and video made the 2D way. 3D means real 3D models/rigs animated the 3D way. Never present 3D from a flat angle or 2.5D as the 2D version, and never present 2D/2.5D as the 3D version. Higgsfield/Kling 4.5/Wan/GPT-6.3 Astra (reel 2026-12-16) get researched, pulled in and wired into all show/cartoon/anime repos under this law: generated video is a 2D-route tool (panels/frames to shots, Grease Pencil cleanup/rigs) and, for 3D shows, previz/reference/inserts only; final 3D stays real 3D rigs in Godot/Blender.

- FINISH FIRST LAW (user, 2026-12-16, all games/shows/everything): agents keep building pipelines, tests, inventories and fixes around the work instead of finishing anything; an animator/studio would have finished Episode 1 by now, AI is supposed to help not hinder, and he has nothing finished to show. From now on every project drives ONE locked-scope finished thing first (rough cut episode, playable match/build) with draft-first proof he can watch/play, polish after. No new pipeline/inventory/perfection lane may jump ahead of the finishable deliverable; reports lead with the finished/watchable/playable thing or exactly what blocks it.

- READY BEFORE CREDITS (user, 2026-12-16): never spend generation credits/money until everything is ready first (script locked, model sheets, start/end frames, prompts, voice, edit timeline) and shown to him; jumping the gun and spending to do it wrong is the failure he keeps catching. Prefer free top-level routes that do as good or better (open weights, daily free tiers) before paid credits.

- ACCOUNTS/TOOLS WIRED INTO REPOS (user, 2026-12-16): everything that can go into show/game work (tools, accounts he authorises, credit routes, top industry-standard method) gets wired directly inside the repos as a non-secret registry/pipeline pack, so he never has to repeat "go get this, go use this, find the best way" to agents again. He has Google AI Pro Flow credits, including a second Google account Marquise Whitaker Gmail account with way more Flow/Veo credits; Higgsfield free account holds 10 welcome credits untouched. No passwords/credential values in repos, ever; saved logins stay in Secure Vault, agent clicks Google/account/Continue.

- CORRECT BY DEFAULT (user, 2026-12-16): work should be done so correct that all he has to do is come in with new ideas. He should not still be repeating something said three months ago a hundred times a day. Every standing rule is applied without being re-asked, checked against the repos/memory/registry before acting and before reporting; if he has to repeat a rule, that is an agent failure to record and fix permanently, not a new instruction.

Tools/accounts registry: docs/higgsfield-anime-pipeline/TOOLS_AND_ACCOUNTS.md in show repos (Flow Pro primary incl. Marquise Whitaker Gmail Pro pool, Higgsfield free 10cr held). Anti-slop: locked model sheets, storyboard start/end frames, Frames-to-Video + Ingredients, one action per short shot, draft-select-retake, Grease Pencil cleanup, edit/sound/captions; never one-prompt text-to-video as finished shot.
<!-- /STANDING-RULES-2026-12-16 -->
