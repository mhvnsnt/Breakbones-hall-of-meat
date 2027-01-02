---
task: me-tutorial-world
date: 2026-12-16
status: host-startup-verified
scope_globs: ["CMakeLists.txt", "src/core/me_*", "src/core/world.cpp", "src/core/game.*", "src/core/kismet.cpp", "src/core/natives_engine.cpp", "src/core/collision.cpp", "src/core/level_collision.cpp", "src/core/animtree.cpp", "src/core/animtree.h", "src/core/vm.h", "tools/me_*", "tests/unit/test_me_*", "docs/ME*.md", "contracts/2026-12-16-me-tutorial-world.contract.md"]
forbidden_globs: ["src/run/**", "**/*.upk", "**/*.vsc", "**/*.alc", "**/*.vpk"]
test_commands:
  - "git diff --check"
  - "cmake --build $D/host-me --target me_world me_cook_collision me_cook_scene amr_scene_lod_build amr_unit_tests me_smoke"
  - "(cd $D/host-me && ./amr_unit_tests)"
  - "$D/host-me/me_smoke $D/plain"
  - "$D/host-me/me_cook_collision $D $OUT/collision"
  - "$D/host-me/me_cook_scene $D $D/sp00-vtex $OUT/scene"
  - "$D/host-me/amr_scene_lod_build $OUT/scene/SP00.vsc $OUT/scene/source-map.csv $OUT/scene/SP00.vsc.vsl"
  - "$D/host-me/me_world $D $OUT/collision $OUT/scene/SP00.vsc"
  - "$D/host-me/me_world $D $OUT/collision $OUT/scene/SP00.vsc --play"
---

# Goal
Activate the seven supplied SP00 levels in cooked order in the same VM as
the GOG loader. Separate an offline world integrity check from running the
actual TrainingArea game startup. D is the external MirrorsEdge-Data root;
OUT is a fresh directory under D.

# Constraints and acceptance
- Decode the owner and all 3746 native actor slots before release. Do not
  substitute export order, a demo pawn, guessed script callbacks or no-ops.
- Verify source-bound ALC3 images, a spawn floor query and every placed
  binding after release. Exclude trigger hulls from blocking sweeps.
- Correction to the original 27-binding target: the independent native
  actor-table census (`$D/reports/me-actor-inheritance.log`) identifies 29
  placed InterpActors (21 explicit components, 8 inherited) and six
  RF_ArchetypeObject children of Prefabs. Verify the exact actor set and
  independent component ownership across ALC3 relocation. All 219 template
  components must be absent from rendering and blocking geometry. Reject
  stale `sp00-alc-1` and `sp00-scene-9` inputs rather than silently hiding them.
- Use the configured GameMode and preserve v536 bytecode. For --play require
  the real controller and pawn, Kismet activation, and no missing natives
  or event failures. Report the first actual dependency if startup fails.
- Bind only verified PC natives. Test QuatFromRotator against the positive
  quarter-turn yaw, using the existing animation conversion. Check the
  actual offline subsystem and target capabilities, not fabricated services.
- Preserve other profiles. No device operations for this host gate; a host
  pass does not validate parkour, animation, replay or campaign progression.

## Host evidence

All nine commands passed with `OUT=$D/world-qual-3/fresh`. See
`$D/reports/me-j3-fresh-*.log` and `docs/ME_WORLD.md`. This is the
stationary 60-tick gate only. The separate audio-startup contract covers
the dependency of scripted Possess on audio, including the mixer setter
outside this contract's source list (commits f0b8d74 and b027660).
