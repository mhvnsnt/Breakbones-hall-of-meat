# RIGHT FIRST TIME — THE LAW (boss's order, 2026-12-05)

The boss's words: "Do everything the right way the first time and stop
doing it half assed and unfinished." This law sits over every other rule
doc in this repo. When a workflow and this law disagree, this law wins.

## 1. Sources arrive perfect — damage is ours

The boss's downloads open perfectly on his machine. If an export, a
skeleton, a texture, or any file comes out of our pipeline broken, OUR
pipeline broke it. Never blame the source, the file, or the circumstances.

Recorded history, so nobody has to relearn it:
- The v1 exporter dropped bones and exported morphs off — exports came
  out with fewer bones and zero shape keys than the source. Pipeline
  fault. The v3 gate exists because of it.
- Model files were truncated (written short) in a disk-full window —
  Mileena, Marisa, Thrud GLBs cut off mid-write. Pipeline fault.
- The retarget bridge v1 transferred bone rotations only and never wired
  the root channel — knockdowns posed around a pelvis pinned at standing
  height. Pipeline fault.

## 2. Full checklist before starting, full checklist before presenting

Every system has a FULL checklist — the whole system, not the piece that
got worked on. Before starting: know the whole checklist. Before
presenting: check the work against ALL of it. A fight is not done when
poses land; it is done when poses + root motion + secondary motion +
audit numbers all pass. A model is not done when it exports; it is done
when its counts match its source and it is proven on screen.

## 3. Nothing half-finished is presented as done

Partial work is labeled PARTIAL in the same message or report that
presents it, with the missing parts named by us — the boss never
discovers a defect we could have found first. Written code, passing
tests, and reports are not proof; the proof-on-screen standard stands
(screenshots/video of it working in game).

## 4. No excuses, no circling

When something breaks: state what broke, name which of our steps broke
it, fix it, prove the fix on screen. Once. No blaming the source, no
repeating the same explanation in circles, no presenting the broken
thing again as if it were fine.

## 5. Pull proven tools first — no homebrew substitutes

Pull in what is already made and proven to work: commercial-grade
tools, open-source systems, and the community's reverse-engineered
tools and formats. Hand-tooling — building our own version from
scratch — is allowed ONLY when:
(a) the boss asks for something innovative,
(b) the thing genuinely does not exist yet, or
(c) it is glue that connects two proven systems together.
Where a proven tool exists, using a homemade substitute is a rule
violation. Homebrew tools are how his games, models, and animations
keep getting broken: one step forward and 10 or 20 steps back, for
months. That ends now. (The v1 exporter in §1 is the standing example:
a standard exporter existed; a homemade script was used anyway, and it
broke perfect files.)

## Where this law lives

This doc · REPO_INDEX_AND_WORKFLOWS.md (standing rule #1) ·
PERFECT_BASE_RULE.md (export-gate consequence) · the export program's
PROGRAM_STATE.md · ~/AGENTS.md · ~/SOUL.md · ~/MEMORY.md. Every task
brief written from now on carries it.

Propagated 2026-12-05 to every first-party project folder on this
machine (Breakbones build, Brutal-Fist, ConcreteDragon, Mochiichao
Crystal, Mochiichao Diamond, Physics Playground, Urban Mayhem,
Western Heart) — status and the GitHub repos still owed are tracked in
PROPAGATION_LEDGER.md.

## §6 — No footnote confessions (boss, 2026-12-05)
Never present a finished-looking deliverable and bury its shortfall in a side note ("the pak wasn't extracted," "rides on a different body"). Unfinished or substituted work is either finished before it is shown, or labeled SUBSTITUTE / PARTIAL in the headline — the shortfall is the first thing said, not the last. A file named for one source must actually be that source. Caught instance: celty_ggst_pumpkin.png presented as the GGST shot while riding the GMod body.

## §7 — A discovered shortfall gets finished, not noted (boss, 2026-12-05)
When a report surfaces an unfinished piece inside work the boss already ordered, the default is to FINISH it in the same motion — the original order was already the instruction. Leaving it as an "honest note" and waiting for him to re-ask is a violation. A note is acceptable only when finishing needs something genuinely outside the original order (his decision, his money, a hard blocker) — and then the note names what unblocks it.
