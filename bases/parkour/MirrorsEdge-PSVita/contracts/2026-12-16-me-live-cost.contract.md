---
task: me-live-cost
status: active
date: 2026-12-16
scope_globs: ["src/core/scene_binding.*", "src/core/animtree.cpp", "src/core/natives_audio.cpp", "src/core/me_*", "src/vita/scene_app.cpp", "src/vita/me_main.cpp", "tools/me_world.cpp", "tools/me_check_input.py", "docs/ME_SP00.md"]
forbidden_globs: ["src/run/**", "**/*.vpk", "**/*.vsc", "**/*.alc"]
test_commands:
  - "cd $D && bash reports/me-j3-cost.sh baseline"
  - "cd $D && bash reports/me-j3-cost.sh optimized scene_binding"
  - "cd $D && python3 -B ../MirrorsEdge-PSVita/tools/me_check_input.py host-me/me_world . world-integrated-1"
  - "cd $D/host-me && ME_AUDIO_DATA_ROOT=$D ME_AUDIO_BANKS=$D/wt-audio-out ./amr_unit_tests"
  - "cmake --build $D/vita-me --target me_vita.vpk-vpk"
---

Measure live simulation and scene sync separately from the GPU. Preserve
all 29 live bindings, body and VM ticks, input semantics, current visibility
and both replay traces. Never replace a missing actor with its template or
weaken a failed check. Report wall time independently of simulation dt.
Baseline: 2.2 FPS on physical Vita; host-only timings are not a substitute
for a second reserved device trial. Keep J3 open below 30 FPS or without
hands-on validation. Stop the device run on changed ownership or a new dump.

The 377-present trial also requires a 0.0567 s replay of the longer stick
hold. It must reach streak speed and brake with no VM errors. Keep the
original 212-sample comparison. Check indexed touch/volume results against
the full ordered scan on the host. Reuse poses only within one pose build.
