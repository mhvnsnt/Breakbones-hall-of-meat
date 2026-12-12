# HANDOFF TEMPLATE — mandatory for every job / worker report

Law: RIGHT_FIRST_TIME.md (§3, §6, §7). Every report handed up — from a
subagent, a cron run, a workshop job, any worker — uses this structure.
A report that skips a section is returned unfinished.

**First-line rule:** if anything in the report is partial or a
substitute for what was ordered, the FIRST line of the report says so:

```
PARTIAL — <what is incomplete, in one line>
```
or
```
SUBSTITUTE — <what was delivered instead of what was ordered, in one line>
```

No exceptions. A finished-looking report whose shortfall first appears
in a closing paragraph is a §6 violation.

---

## 1. Ordered

What the boss (or the assigning agent) actually ordered, in plain
words. Quote the order where it matters. If the order was ambiguous,
say what interpretation was used — do not silently pick one.

## 2. Delivered

What exists now that did not exist before, or what changed. Every item
named concretely: file paths, commit hashes, counts, sizes. "Worked on
X" is not a deliverable; "X exists at this path, this size" is.

## 3. Verified — how

For EACH deliverable in §2, the proof, in one of these forms:

- **Hash / byte check** — the command run and the matching value
  (e.g. SHA-256 of source vs. output, byte-for-byte comparison).
- **Counts** — source count vs. delivered count (bones, shape keys,
  files, lines), with the command that produced them.
- **On-screen proof** — screenshot or video of it working, path given.
  Written code, passing unit tests, and this report itself are NOT
  proof of a visual or in-game claim.
- **Verifier** — `law/verify_deliverables.py` output for the repo,
  where the deliverable is a file in a proof / screenshots / renders /
  videos folder.

A deliverable with no verification entry does not count as delivered;
list it in §4 instead.

## 4. Shortfalls

Every gap between §1 and §2, one row each, each marked exactly one of:

- **FINISHED** — the gap was found and closed inside this same job.
  State how it was closed and where its verification lives in §3.
- **BLOCKED** — the gap cannot be closed inside this job. State, in
  this order: (1) what blocks it, (2) exactly what unblocks it,
  (3) whose call or action that is (boss / main agent / external).

Rules for this section:

- A shortfall may never appear as a bare remark, an aside, or a
  closing comment anywhere in the report. If it is worth mentioning,
  it is a §4 row.
- Per §7: a shortfall inside work that was already ordered gets
  FINISHED in the same job. BLOCKED is only for what genuinely needs
  something outside the original order — the boss's decision, the
  boss's money, or a hard external blocker.
- Per §6: if any §4 row is BLOCKED, or any deliverable is a
  substitute, the first-line rule at the top of this template applies.

## 5. Commits / landing

Where the work landed: repo, branch, commit hashes — or, if it is not
committed, exactly where it sits and what remains for it to land.
Work staged only in a scratch folder is reported as BLOCKED in §4
(scratch folders do not survive restarts; the repo is the record).
