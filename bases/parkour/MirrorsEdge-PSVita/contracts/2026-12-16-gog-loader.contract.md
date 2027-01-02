---
task: gog-loader
date: 2026-12-16
status: active
scope_globs:
  - "contracts/2026-12-16-gog-loader.contract.md"
  - ".gitignore"
  - "README.md"
  - "docs/ME*.md"
  - "docs/UE3_COMPATIBILITY_MATRIX.md"
  - "src/core/{package,stream,linker,instance,script,vm}.*"
  - "src/core/objects.h"
  - "src/host/{amr_inspect,amr_natives,amr_instances,me_*}.cpp"
  - "CMakeLists.txt"
  - "tools/me_*.py"
  - "tests/unit/test_package.cpp"
  - "tests/test_me_*.py"
forbidden_globs:
  - "**/*.{u,upk,umap,me1,xxx,tfc,bik,exe,rar,bin,dmp}"
  - "tests/golden/**"
test_commands:
  - "cmake --build $D/build -j 10 --target amr_inspect amr_natives amr_instances amr_unit_tests"
  - "$D/build/amr_unit_tests package"
  - "python3 tools/me_audit.py $D/game/TdGame/CookedPC"
max_failures: 2
---

# Goal
Measure the supplied GOG 41238 package family and load the complete script
dependency set for Core, Engine and TdGame in the host runtime. Produce a
repeatable native inventory and select a tutorial map by observed content.

# Non-goals
- No hardware access, installer execution, distribution, or Alice data access.
- Bytecode coverage does not imply native implementations or playable levels.

# Constraints
- Keep all inputs, dumps, inventories, builds and converted data outside Git.
- Preserve console v690 tests. Gate divergent layouts on measured format.
- Never hide failures, remove imports or substitute placeholder bytecode.

# Acceptance tests
| # | Check | Command | Expected |
|---|-------|---------|----------|
| 1 | Format | `python3 tools/me_audit.py $D/game/TdGame/CookedPC` | Version, compression, scripts and map counts measured |
| 2 | Regression | `$D/build/amr_unit_tests package` | Pass synthetic packages |
| 3 | Link | `$D/build/amr_inspect $D/plain $PKGS --check-script-boundaries` | All fields and scripts exact, no unresolved imports; report synthesis separately |
| 4 | Inventory | `$D/build/amr_natives $D/plain $PKGS --csv $D/natives.csv` | TdGame rows equal independent declaration count |
| 5 | Isolation | `git diff --name-only 3f8be68` | Source, tests, build rules and documentation only |

# Plan sketch
1. Extract read-only inputs outside the worktree and audit headers and bodies.
2. Report observations before changing the format readers.
3. Adapt the package, reflection, script and tag paths; compare both load modes.
4. Check script branches, inventory native declarations and document evidence.

# Context
`D=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data` under WSL Ubuntu_24_04. `PKGS` is the measured
dependency set, not a hardcoded list of three files. The inherited assumptions
are in `package.cpp:39`, `linker.cpp:654`, `script.cpp:253`, `instance.cpp:319`.
Scope follow-up: `objects.h` needs the Outer header-property discriminator;
the real `Core.Object.GetPackageName` failed on a nested object without it.

# Escalation and autonomy
After two failures inspect raw evidence before changing approach. Report any
remaining discrepancies, scope changes or missing assets; never relax a check.
Choose local tooling and offline conversion details from measured data.
