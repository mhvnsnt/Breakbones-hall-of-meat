# INDUSTRY STANDARD — 2026 commercial-studio practice vs Breakbones' real state

**Repo:** `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC) · **Set up:** 2026-12-04, from a live inventory of the repo read the same day (root tree, commits, open PRs/issues, `package.json`, `src/`, and the repo's own `AGENTS.md` / `HANDOFF.md` / `WORKING-METHOD.md`) · Each row labels this repo **Verified present**, **Partial**, **Missing**, or **Unknown** — based only on what was actually read in the repo on 2026-12-04. A label is a claim; every row says what the label rests on.

---

| # | Studio practice (2026) | Breakbones state | Evidence |
|---|---|---|---|
| 1 | Trunk-based git: short-lived branches, everything lands through PRs to one main line | **Partial** | The rule is written and binding ("Branch → PR → merge, always", `HANDOFF.md` §4) and the merged history follows it (PRs #3, #4). But PRs #1 and #2 have been open since 2026-11-19/20 on an old base — not short-lived — and `main` has had no commits since 2026-11-27 |
| 2 | CI checks on every push and PR | **Missing** | No `.github/` directory exists in the root tree read 2026-12-04. `WORK_QUEUE.md` item 3 adds it |
| 3 | Deletion / data-loss guard in CI | **Missing** | No workflows at all (row 2). Sister repos in this studio run a `no-deletion-guard`; this repo does not yet |
| 4 | Green-build discipline: main is known-good | **Partial** | Verified locally, not in CI: the 2026-12-04 processing sweep installed (`--legacy-peer-deps`), built clean, and ran the game live with a screenshot. No CI exists to keep that true on every merge |
| 5 | Automated verification: tests, type check, lint | **Partial** | Type check exists and is real: `npm run lint` = `tsc --noEmit`. There is no test script, no test runner in `package.json`, and no test files found in `src/`. No separate linter config exists |
| 6 | Build pipeline produces the shippable artifact | **Partial** | `npm run build` (Vite build) works and produces `dist/`. But there is no release pipeline, no tags, and no releases in the repo — the artifact goes nowhere yet |
| 7 | ADRs (architecture decision records) | **Missing** | No `docs/adr/` or equivalent in the tree. Decisions live in `HANDOFF.md` §6 and PR bodies only |
| 8 | Asset provenance by checksum manifest | **Missing** (nothing to track yet) | No manifest exists — and no binary assets exist either (repo ~472 KB, code-only). The standard is set in `PIPELINES.md` §4 and `WORK_QUEUE.md` item 6 so the first asset lands with its SHA-256 recorded |
| 9 | Performance budgets (bundle size, frame time) | **Missing** | No budget is written anywhere in the repo, despite the phone-only bar in `HANDOFF.md` §4. `WORK_QUEUE.md` item 7 |
| 10 | Pickup documentation: a new agent can start from the docs | **Partial** | `HANDOFF.md` + `WORKING-METHOD.md` + `AGENTS.md` exist and are structured for pickup — but `HANDOFF.md` is stale (dated 2026-11-22, says no gameplay is recorded while `src/` holds a working game) and there is no README. `WORK_QUEUE.md` items 1 and 5 |
| 11 | Secrets hygiene: no credentials in the repo, env via placeholders | **Verified present** | `.gitignore` covers `.env*` except `.env.example`; `.env.example` carries placeholders only; the key is injected at runtime per its own comments. The repo is public, so this row must stay Verified — recheck it on every PR |
| 12 | Dependency hygiene: a clean install from a fresh checkout | **Partial** | Install works only with `npm install --legacy-peer-deps` (Vite 8 peer conflict, found by the 2026-12-04 sweep), and the package manager is ambiguous (`bun.lock` committed, npm-style scripts). `WORK_QUEUE.md` item 4 |

## How to use this file

When a row's state changes, change the label **in the same PR** and update the evidence line to name what was read or run. A label without fresh evidence is worse than an honest **Missing**.
