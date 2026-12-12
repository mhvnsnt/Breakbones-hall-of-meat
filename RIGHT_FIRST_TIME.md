# RIGHT FIRST TIME — THE LAW (boss's order, 2026-12-05)

Project: Breakbones (upgraded build)

The boss's words: "Do everything the right way the first time and stop
doing it half assed and unfinished." This law sits over every other rule
doc in this project. When a workflow and this law disagree, this law
wins. (Canonical text: RIGHT_FIRST_TIME.md in the XXXSL repo,
~/workspace/gta6-sports-league-mod/.)

## 1. Sources arrive perfect — damage is ours

The boss's downloads and source files open perfectly on his machine. If
an export, a skeleton, a texture, an animation, or any file comes out
of our pipeline broken, OUR pipeline broke it. Never blame the source,
the file, or the circumstances. Standing example from the league repo:
a homemade exporter script dropped bones and exported morphs off —
perfect sources came out with broken skeletons because OUR tool was
wrong, not the files.

## 2. Full checklist before starting, full checklist before presenting

Every system has a FULL checklist — the whole system, not the piece
that got worked on. Before starting: know the whole checklist. Before
presenting: check the work against ALL of it. A system is not done when
its newest piece works; it is done when every part of it passes and is
proven on screen.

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
months. That ends now.
