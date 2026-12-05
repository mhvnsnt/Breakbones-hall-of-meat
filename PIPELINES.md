# PIPELINES — how work moves in Breakbones

**Repo:** `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC) · **Set up:** 2026-12-04, from a live inventory of the repo read the same day (root tree, commits, open PRs/issues, `package.json`, `src/`, and the repo's own `AGENTS.md` / `HANDOFF.md` / `WORKING-METHOD.md`)

---

## 1. Code pipeline (the only pipeline that exists today)

```text
feature branch → edit → npm run lint (tsc --noEmit) → npm run build (vite build)
→ PR → boss/agent review → merge to main → playable build the boss opens on his phone
```

- **Branch → PR → merge, always.** Never push to `main` directly. Add-only, zero-conflict PRs, no force pushes (`HANDOFF.md` §4).
- **Install today needs a flag:** `npm install --legacy-peer-deps` (Vite 8 peer conflict — `WORK_QUEUE.md` item 4 fixes this). A `bun.lock` is committed, so Bun is the other install route; the repo has not named one as standard (see `TOOLCHAIN.md`).
- **Dev run:** `npm run dev` — Vite on port 3000, host `0.0.0.0` (that is what makes the phone link work).
- **Verified working:** on 2026-12-04 the boss's processing sweep installed, built clean, and ran this repo live (screenshot evidence). That is a local verification, **not** CI — see §2.

## 2. The gates, honestly

| Gate | Command | Exists? | Runs where |
|---|---|---|---|
| Type check | `npm run lint` (= `tsc --noEmit`) | Yes, in `package.json` | Local only |
| Build | `npm run build` (= `vite build`) | Yes | Local only |
| Tests | — | **No test script, no test files found in `src/`** | Nowhere |
| CI | — | **No `.github/workflows/` in the repo** | Nowhere |
| Deletion guard | — | Not in this repo (sister repos have one) | Nowhere |

`WORK_QUEUE.md` item 3 wires the first two into CI and adds the guard. Until then, **the agent runs the gates locally and reports the actual output in the PR** — "green" means the commands were run, not assumed.

## 3. Release pipeline

**There is none yet — and no releases exist in this repo.** No tags, no deploy config, and no hosting step are recorded in the tree read 2026-12-04. The playable build today is the local Vite dev/preview server. When a release route is chosen (the boss's call), it gets written here with: the command, the destination, and how the boss opens it on his phone.

## 4. Asset pipeline

- **Today:** the repo carries no 3D models, textures, or audio files — the game is code-only (`src/` + the sound engine synthesizes audio in code). Largest file in the repo is `bun.lock` (~75 KB).
- **The rule when assets arrive (PULL-IN-FIRST):** pull complete existing assets in full — every companion file (textures, rigs, physics, materials) — never a partial grab. Hand-building only fills gaps, and the PR says what was searched.
- **Big binaries are tracked by checksum manifest, not committed raw** — `WORK_QUEUE.md` item 6 starts the manifest before the first big asset lands.
- **Provenance:** every asset's source and license get recorded with it. `WORKING-METHOD.md` is binding: source material is a construction kit; proprietary characters/names/logos/branding are replaced with the boss's own original material. This repo is **public** — nothing unlicensed ships here.

## 5. Docs pipeline

- `HANDOFF.md` updates in the same PR whenever the state of the game changes (its own rule).
- This workshop set updates the same way: queue items move in `WORK_QUEUE.md`, claims close on `BOARD.md`, and `INDUSTRY_STANDARD.md` labels change only when the evidence changes.
