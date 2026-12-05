# WORK QUEUE — Breakbones, in order

**Repo:** `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC) · **Set up:** 2026-12-04, from a live inventory of the repo read the same day (root tree, commits, open PRs/issues, `package.json`, `src/`, and the repo's own `AGENTS.md` / `HANDOFF.md` / `WORKING-METHOD.md`)

**The rule: stabilization before new features.** Items are in the order they should be picked up. Each item says why, what proof counts, and its status on 2026-12-04. Nothing here was invented — every item comes from the live inventory.

---

## 1. Refresh `HANDOFF.md` to match the real game

- **Why:** `HANDOFF.md` (2026-11-22) says "No gameplay, slice, or design is recorded in the repo" and lists the game's design as an open question. That is not true of the tree: `src/` holds a working game (~3,800 lines — ragdoll physics, stunt world, X-ray damage viewer, challenges, locations, mobile HUD, sound engine), `metadata.json` describes it in full, and the 2026-12-04 processing sweep built it clean and ran it live with a screenshot. The next agent who trusts the handoff will re-derive finished work or ask the boss questions the code already answers.
- **Proof:** `HANDOFF.md` updated in a normal PR (add/correct, no silent deletions): what the game is, what is in `src/`, the current head, and the real next steps. Its §6 open decisions shrink to what is genuinely still open.
- **Status:** Not started.

## 2. Decide the open docs-rule PRs #1 and #2

- **Why:** PR #1 ("Docs: sourcing rule", 2026-11-19) and PR #2 ("Docs: pre-made parts first rule", 2026-11-20) are the only open PRs, and there are **zero open issues**. Both are based on old commit `2e5a9a8b` (2026-10-27) — before the HANDOFF (PR #3) and the PULL-IN-FIRST LAW (PR #4) landed. PR #2's rule substantially overlaps the PULL-IN-FIRST LAW already in `AGENTS.md`, so it may be closable as superseded; PR #1 has no merged equivalent. Rules sitting in open PRs are not rules — agents on `main` cannot see them.
- **Proof:** Each PR merged, refreshed-then-merged, or closed with a written reason. The merge call is the boss's (`HANDOFF.md` §6 already lists it as his); the freshness/conflict check is agent work and comes first.
- **Status:** Not started. Blocked on nothing except the triage, then the boss's call.

## 3. Add CI: build + typecheck on every PR, plus a no-deletion guard

- **Why:** This repo has **no `.github/workflows/` at all** — nothing checks a PR before it merges. The sister repos run a `no-deletion-guard` workflow for exactly the failure this family of repos has lived through. The checks to wire already exist as scripts: `npm run build` (Vite build) and `npm run lint` (`tsc --noEmit`).
- **Proof:** A workflow file in `.github/workflows/` that runs install + build + lint on push to `main` and on PRs, and a guard workflow that fails a PR with deletions unless the boss labels it approved. First green run visible on a PR.
- **Status:** Not started.

## 4. Fix the install peer conflict so a plain install works

- **Why:** The 2026-12-04 sweep could only install with `npm install --legacy-peer-deps` (a Vite 8 peer conflict in the dependency set). Every new agent and every CI run will hit the same wall until the dependency set is reconciled.
- **Proof:** A clean checkout installs with a plain `npm install` (or the repo standardizes on Bun — `bun.lock` is committed — and the docs say so in `TOOLCHAIN.md`), then `npm run build` and `npm run lint` pass.
- **Status:** Not started.

## 5. Add a root `README.md`

- **Why:** There is no README — `HANDOFF.md` §5 says pickup starts at `WORKING-METHOD.md` instead. A public repo with no README gives a visitor (and a phone-first boss) nothing to open. It should say what the game is (use `metadata.json`'s own words), how to run it, and point at `HANDOFF.md` / `WORKSHOP.md`.
- **Proof:** `README.md` at root on `main`, via branch → PR, matching the real stack and scripts.
- **Status:** Not started.

## 6. Start the checksum manifest before assets grow

- **Why:** Today the repo is small (~472 KB; the largest file is `bun.lock` at ~75 KB) and carries no big binaries — which is exactly when starting a manifest is cheap. The studio standard (see `INDUSTRY_STANDARD.md`) is: big binaries are tracked by a committed checksum manifest, not committed raw. The first GLB/texture/audio asset that lands should land with its SHA-256 in the manifest.
- **Proof:** A manifest file (name it in `PIPELINES.md` when created) with an entry for every asset over ~1 MB, and the rule written where asset work starts.
- **Status:** Not started. No assets over that size exist yet — this is prevention, not repair.

## 7. Write down performance budgets for the phone build

- **Why:** The boss's bar is a build he can open and play on his phone (`HANDOFF.md` §4, phone-only rule). No budget exists anywhere in the repo — no bundle-size target, no frame-time target, nothing. A ragdoll/Three.js game on a phone needs both numbers written down before features pile up.
- **Proof:** Budgets written in `INDUSTRY_STANDARD.md` / `PIPELINES.md` (bundle size, target frame rate on a mid-range phone), and the build's actual current numbers recorded next to them from a real build.
- **Status:** Not started. Needs the boss's call on the target if the first measured numbers are far off.

## 8. Game features — only after 1–4 are moving

- **Why:** The game exists and boots; what it grows next is the boss's call, not an agent's guess. `HANDOFF.md`'s old claim that the design is undefined is stale (item 1 fixes the doc), but the *next* feature order is still his to name.
- **Proof:** Per feature: the acceptance terms the boss named, shown working in a live playable build (screenshot/video the checker actually looked at) — this repo's proof-on-screen bar.
- **Status:** Waiting on the boss's feature order.

## 9. Land this workshop set

- **Why:** This document and its six companions only help if they are in the repo, on `main`, where agents actually read.
- **Proof:** All seven files present at repo root on `main`, via branch → PR → merge, no deletions.
- **Status:** In progress (drafted 2026-12-04; the `BOARD.md` claim row is already written).
