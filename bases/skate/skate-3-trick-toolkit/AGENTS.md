# Agent operating contract

This repository is research-grade. Read `README.md`, `PROJECT_STATE.md`,
`ROADMAP.md`, `docs/ANIMATION_PIPELINE.md`, and `harness/README.md` before
making source changes.

## Non-negotiable rules

- Never commit extracted Skate 3 data, DLC, saves, executables, ABIN/RX2
  assets, Blender files made from retail assets, IDA databases, dumps, logs,
  videos, or build products.
- Users must supply their own legally obtained game data under ignored local
  paths.
- Keep paths repository-relative or configurable. Do not commit workstation
  paths, account names, secrets, or tokens.
- Use native VBR for animation leaf replacement. RAW leaf substitution is an
  unsafe research path and is not the supported authoring workflow.
- Treat visual observation as final animation acceptance, but use internal
  telemetry for boot, binding, stream evaluation, input, scoring, and lifecycle
  claims.
- Do not claim custom-trick parity. Custom identity, HUD metadata, scoring,
  stats, mission integration, and publication timing are still incomplete.
- Preserve unrelated local changes. Do not reset or clean a user's worktree.

## Expected validation

Run:

```text
python -m unittest discover -s tests -v
python dev/audit_public_tree.py .
python -m skate3_anim --json doctor
```

Run `Initialize-Dependencies.ps1` before configuring the recomp. It preserves
the SDK as a submodule while applying the source-controlled harness overlay and
the documented replacement for the SDK's unavailable imgui gitlink.

For animation work, also perform identity, body-only, and board-only controls;
inspect the generated receipt; verify native-VBR decode error; launch through
the harness with the exact fixture; and record the asset hash and telemetry.
