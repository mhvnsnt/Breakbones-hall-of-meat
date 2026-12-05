# BOARD — who is working on what in Breakbones right now

**Repo:** `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC) · **Set up:** 2026-12-04, from a live inventory of the repo read the same day (root tree, commits, open PRs/issues, `package.json`, `src/`, and the repo's own `AGENTS.md` / `HANDOFF.md` / `WORKING-METHOD.md`) · Adapted from the Bannon repo's `WORK_BOARD.md` pattern, same as the sister game repos.

---

**Read this file before you touch game code.** This repo is small (7 commits on `main`) and has already had the drift problem this board prevents: two docs PRs (#1, #2) have sat open since 2026-11-19/20 on an old base, while `main` moved on without them (PRs #3 and #4 merged after they were opened).

## The rules

1. **Look before you start.** Read the Active Claims table, the recent commits on your area, and the open PR list.
2. **Claim before you edit.** One row: today's date, your agent/session name, the exact files or area, one plain sentence on what you are doing.
3. **Branch → PR → merge.** Never push work-in-progress to `main`.
4. **Close your claim when you stop**, finished or not, and say the state you left behind (checks green/red, PR number, what is still open). A stale claim older than a day with no commits is free for the next agent to take over — note the takeover in the row.
5. **Deletions are named, never silent.** Before every commit and merge, read the deletion list. Every deleted file must be one your task meant to delete. A deletion you cannot explain is a hard stop.
6. **No sparse or partial checkouts for commits.** A commit from a tree that cannot see the whole repo silently deletes what it cannot see. Verify your tree matches the branch first.
7. **Do not touch another lane's work.** If it blocks you, say so here and in your report.

## Active claims

| Date | Agent | Files / area | Doing what | State left behind |
| --- | --- | --- | --- | --- |
| 2026-12-04 | Muse (boss's main session) | Docs only: `WORKSHOP.md`, `BOARD.md`, `WORK_QUEUE.md`, `PIPELINES.md`, `TOOLCHAIN.md`, `AGENT_WORKFLOW.md`, `INDUSTRY_STANDARD.md` (new files, repo root) | Setting up the workshop/studio document set for this repo, matched to its real state | Game files untouched by this change; no deletions |

## Standing ownership (until triage says otherwise)

| Area | State | Note |
| --- | --- | --- |
| Docs-rule PRs #1 and #2 | **Unclaimed — boss decides merges** | Open since 2026-11-19/20, both based on old commit `2e5a9a8b`. #2's rule overlaps the PULL-IN-FIRST LAW already merged via PR #4. See `WORK_QUEUE.md` item 2 |
| `HANDOFF.md` accuracy | Unclaimed | Dated 2026-11-22; says no gameplay is recorded, but the game code exists and boots. Refresh is `WORK_QUEUE.md` item 1 |
| Game code (`src/`) | Unclaimed | No open issues on GitHub. Features wait until the stabilization items are moving |

## Recently closed

| Date | Agent | What happened |
| --- | --- | --- |
| 2026-11-27 | mhvnsnt (via PR #4) | PULL-IN-FIRST LAW merged into `AGENTS.md` — current `main` head `ce99e043ecfa73a49bf57b20b75d5db4e33943b3` |
| 2026-11-22 | mhvnsnt (via PR #3) | `HANDOFF.md` pickup doc landed on `main` |
| 2026-10-27 | mhvnsnt | `WORKING-METHOD.md` statement added |
| 2026-10-26 | mhvnsnt | Project initialized: React + Vite + TypeScript + Tailwind + Three.js scaffold, with the game code in `src/` |
