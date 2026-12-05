# WORKSHOP — the control room for Breakbones: Hall of Meat

**Repo:** `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC) · **Set up:** 2026-12-04, from a live inventory of the repo read the same day (root tree, commits, open PRs/issues, `package.json`, `src/`, and the repo's own `AGENTS.md` / `HANDOFF.md` / `WORKING-METHOD.md`)

---

## What this game is (from the repo itself)

**Breakbones: Hall of Meat 3D** — a free-flow, physics-based stunt sandbox: ragdoll mechanics, bone-breaking "Hall of Meat" X-ray impacts, vehicles, parkour, and destructible environments (that is `metadata.json`'s own description, and `index.html` agrees). The game code is real and it boots:

- `src/App.tsx` (415 lines) — game shell, challenges, state
- `src/components/` — `GameCanvas` (340), `MobileHUD` (353), `XRayDamageViewer` (428), `LocationSelector` (123), `ChallengesModal` (80)
- `src/physics/ragdoll.ts` (669) and `src/physics/destructibles.ts` (368) — the physics core
- `src/game/stuntWorld.ts` (440) — stunt spots/world
- `src/audio/soundEngine.ts` (478), `src/types/game.ts` (66)

Stack: React 19 + TypeScript + Vite, Three.js, Tailwind CSS 4. See `TOOLCHAIN.md` for the full list.

## The one warning on the door

**`HANDOFF.md` is stale.** It is dated 2026-11-22 and says no gameplay or design is recorded in this repo — but the game code above was already in the tree, and on 2026-12-04 the boss's processing sweep built this repo clean and ran it live (ragdoll on the ramp, injury banner, pose controls; screenshot filed in the league project's sweep records). Trust the code and the live build over the handoff doc until `WORK_QUEUE.md` item 1 fixes it.

## How work runs here

1. **Read first:** `HANDOFF.md` (with the warning above), then `AGENTS.md` (the PULL-IN-FIRST LAW), `WORKING-METHOD.md`, this file, and `BOARD.md`.
2. **Claim before you edit** — one row on `BOARD.md`.
3. **Take work from `WORK_QUEUE.md`** — stabilization first, features after.
4. **Branch → PR → merge, always.** Never push to `main` directly. Add-only, zero-conflict PRs, no force pushes (the repo's own rule, `HANDOFF.md` §4).
5. **Prove it on screen.** This repo's bar: the work proves itself in a live playable build the boss can open on his phone — never a text-only "done".
6. **Close your claim** on `BOARD.md` when you stop, and update `HANDOFF.md` in the same PR if the state of the game changed.

## The document set

| File | Job |
|---|---|
| `WORKSHOP.md` | This control room — the map of how the studio runs |
| `BOARD.md` | Who is working on what right now (claim before you edit) |
| `WORK_QUEUE.md` | The ordered queue — stabilization first |
| `PIPELINES.md` | How code/assets move: branch, build, verify, release |
| `TOOLCHAIN.md` | The exact tools and versions this repo actually uses |
| `AGENT_WORKFLOW.md` | The step-by-step working method for any agent |
| `INDUSTRY_STANDARD.md` | 2026 studio practice vs this repo's real state, honestly labelled |

## Standing laws already in this repo (do not restate, obey)

- **PULL-IN-FIRST LAW** (`AGENTS.md`, merged via PR #4, 2026-11-27): never hand-build what already exists — pull in complete existing work first; hand-building only for gaps, and the PR says what was searched.
- **Working method** (`WORKING-METHOD.md`): source material is a construction kit; anything proprietary (characters, names, logos, branding) is replaced with the boss's own original material.
- **Checkpoint-and-save, no-temp-storage, real-source-only, no-gaps, phone-only** (`HANDOFF.md` §4).
- **This repo is PUBLIC.** Extra care: no secrets, no personal info, no unlicensed material in any commit, ever. See `AGENT_WORKFLOW.md` §3.
