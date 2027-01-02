---
task: tutorial-cook
date: 2026-12-16
status: active
scope_globs:
  - "tools/me_*.py"
  - "docs/ME*.md"
  - ".gitignore"
  - "contracts/2026-12-16-tutorial-cook.contract.md"
forbidden_globs:
  - "**/*.{me1,umap,upk,mep,bik,tfc,u,dds,png,bin,exe}"
test_commands:
  - "python3 tools/me_scene.py $D/game/TdGame/CookedPC $D/tutorial.mep"
  - "python3 tools/me_audit.py $D/game/TdGame/CookedPC"
max_failures: 2
---

# Goal
Measure and cook the persistent SP00 tutorial's PC geometry, 2D lighting
bindings and texture buffers offline as a first input for a Vita renderer.

# Constraints and non-goals
- Use only local data in `D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data`, never the physical Vita.
- Keep original inputs read-only; no game-derived content in git.
- Do not infer the shading equation, gameplay, actual draw calls or Vita RAM
  from counts or a successful pack build.

# Acceptance tests
| Check | Command | Expected |
|---|---|---|
| Cook | `python3 tools/me_scene.py $D/game/TdGame/CookedPC $D/tutorial.mep` | Valid mesh indices, bounded texture payloads and resolved 2D planes |
| Regression | `python3 tools/me_audit.py $D/game/TdGame/CookedPC` | Census unchanged |

# Plan and escalation
Re-use the audited package tables. Check section ranges, stream counts,
placement references and mip dimensions against the actual data before
emitting a local pack. Report unsupported forms and missing tooling instead
of counting them as working. The renderer and device proof are separate gates.
