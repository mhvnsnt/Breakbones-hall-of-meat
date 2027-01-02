---
task: me-live-parkour
date: 2026-12-16
status: active
scope_globs: ["CMakeLists.txt", "src/core/actor_collision.cpp", "src/core/world.h", "src/core/me_parkour.*", "src/core/me_world.*", "src/core/animtree.*", "src/vita/me_*", "src/vita/scene_app.*", "tools/me_world.cpp", "tools/me_parkour_probe.cpp", "tests/unit/test_me_*", "docs/ME_*"]
forbidden_globs: ["**/*.upk", "**/*.amb", "**/*.vpk", "**/*.alc", "**/*.vtex", "**/*.vsk", "**/*.van"]
test_commands:
  - "cmake --build $D/host-me --target me_parkour_probe me_world amr_body_cook me_boot me_cook_collision amr_unit_tests"
  - "cd $D && bash reports/me-j3-cost.sh liveparkour"
  - "cd $D && python3 -B reports/me-j3-traces.py"
  - "cd $D && for c in jump slide vault grab wall; do host-me/me_parkour_probe $FRESH_STAGE $COOK/collision $c || exit 1; done"
  - "cmake --build $D/vita-me --target me_vita.vpk-vpk"
---

Baseline fa815bc: 521 physical frames in 18.25 seconds, 28.5 FPS with
both sticks, no new dump. Target sustained live 30 FPS, not a fixed view.
Use only the supplied PC data, actors and animations. Preserve all visible
geometry, current property writes, actor order, input and one mixer tick.
Do not invent a route for a missing actor or label probe starts as progress.
Honor existing device reservations. Stop on new dumps, wrong app, failed
hashes or unverified transfers. Check clock restoration and release the
reservation before returning to host work. Report hardware separately
from isolated move probes and host timing.
