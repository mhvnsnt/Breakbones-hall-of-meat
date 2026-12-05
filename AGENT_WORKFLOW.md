# AGENT WORKFLOW — how agents work in Breakbones

**Repo:** `mhvnsnt/Breakbones-hall-of-meat` (PUBLIC) · **Set up:** 2026-12-04, from a live inventory of the repo read the same day (root tree, commits, open PRs/issues, `package.json`, `src/`, and the repo's own `AGENTS.md` / `HANDOFF.md` / `WORKING-METHOD.md`) · It pulls this repo's own laws together in one place — it does not replace them. The binding texts are `AGENTS.md`, `HANDOFF.md`, and `WORKING-METHOD.md`.

---

## 1. Before you touch anything

1. Read `HANDOFF.md` first — with the staleness warning in `WORKSHOP.md` (it predates the merged PR #4 and understates the game code in `src/`). Then `AGENTS.md` and `WORKING-METHOD.md`.
2. Read `WORKSHOP.md` and claim your work on `BOARD.md` — one row, before your first edit.
3. Take the job from `WORK_QUEUE.md` (top unblocked item) or the job the boss named. Resume from the stated next step — never restart, never re-derive finished work.
4. Check the tree you are standing on: recent commits on your area, open PRs that touch it, and that your checkout is complete (no sparse/partial tree — see §4).

## 2. The shape of every job

**Feature branch + PR for everything.** Never push work-in-progress to `main`. The repo's own rule (`HANDOFF.md` §4): "Branch → PR → merge, always. Never push to main directly. Add-only, zero-conflict PRs, no force pushes."

1. **Branch** from current `main`. Name it for the job.
2. **Build in small, finished steps.** Land work in the repo as it completes — no temp storage (the no-temp-storage law), nothing left only in a scratch folder.
3. **Pull in first.** Before writing new code, assets, or pipelines, search for and pull in complete existing work (the PULL-IN-FIRST LAW, `AGENTS.md`). The PR must say what was searched and used.
4. **Run the gates** (see `PIPELINES.md` §2): `npm install --legacy-peer-deps` until queue item 4 lands, then `npm run lint` and `npm run build`. There is no test suite and no CI in this repo yet — say so in the PR instead of implying coverage that does not exist.
5. **Open the PR** with: what changed, what was searched/used that already existed, the gate results (actual output), and proof for anything visual — a live playable build and screenshots you actually looked at. This repo's bar is proof on screen, openable on the boss's phone.
6. **Merge only when all of these are true:** GitHub says the PR merges cleanly, the deletion list is empty, and the local gates pass. (There is no CI to be green yet — queue item 3.) A conflicting or lossy PR stays open with a comment naming the blocker. The boss decides merges where `HANDOFF.md` §6 says it is his call — the open docs PRs #1 and #2 are exactly that case; do not merge them on your own.
7. **After merge:** close your `BOARD.md` claim with the state you left, and update `HANDOFF.md` in the same PR if the state of the game changed.

## 3. Secrets and safety checks before every push

- **This repo is PUBLIC.** Anything committed is visible to the world, forever. That raises every bar below.
- **Credentials never get committed.** `.env` is git-ignored; only `.env.example` (placeholders) is committed. An agent never writes a secret value — including the Gemini API key — into a file, a doc, a PR, or a chat report. Names of secrets may be written; values may not.
- **No unlicensed material.** Per `WORKING-METHOD.md`, source material is a construction kit and proprietary characters/names/logos/branding are replaced with original material. In a public repo there is no "private reference" shelf — if it is not owned, licensed, or open-licensed, it does not get committed.
- **Deletion check before every commit and every merge.** Read the diff stat. Every deleted file must be one your task meant to delete. A deletion you cannot explain is a hard stop: do not commit, do not push, report what you found.

## 4. Tree and history discipline

- **Own the tree.** Never commit from a working tree you did not fully populate or verify. Before committing, check the file count against the branch you started from (your own changes aside). A tree missing files you did not delete is damaged — do not sweep it into history.
- **No sparse-commit.** Never commit or push from a sparse or partial checkout; it silently deletes everything it cannot see.
- **No history rewriting.** No force-push, no rebase/amend of pushed work, no branch or asset deletion without a backup and the boss's approval.
- **Conflicts: keep both sides.** If keeping both sides is impossible, stop and name the conflict — do not pick a winner silently.
- **Checkpoint as you go.** The checkpoint-and-save law (`HANDOFF.md` §4): the repo is the save; resume, never restart.
- **Do not change unrequested things.** A fix for one system does not touch another. Locked settings stay locked until the boss says otherwise.

## 5. How to report to the boss

- **Plain, simple words.** The boss is an artist and a creative, not a developer. Lead with what he can see: what changed in the game, what to open, what happens next.
- **Proof, not process.** "Done" means evidence: a PR link, gate output, a screenshot actually viewed, a build he can open on his phone. Never claim a visual result you did not look at.
- **Failures first and honestly.** Name the exact blocker, the exact error, and the one step that unblocks it.
- **Do exactly what was asked.** When a request is ambiguous, ask instead of quietly swapping in a cheaper or placeholder approach — and if you do take a shortcut, say so in the open.
