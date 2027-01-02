---
task: me-live-glue
date: 2026-12-16
status: active
scope_globs: ["CMakeLists.txt", "src/core/config.cpp", "src/core/linker.*", "src/core/package.*", "src/core/audio_runtime.*", "src/core/kismet.*", "src/core/me_hud.*", "src/core/me_world.*", "src/vita/audio_out.*", "src/vita/me_*", "src/vita/render.*", "src/vita/scene_app.*", "tests/unit/test_me_*", "tools/me_boot.cpp", "tools/me_world.cpp", "docs/ME_*"]
forbidden_globs: ["src/run/**", "**/*.vpk", "**/*.amb", "**/*.upk", "**/*.alc"]
test_commands:
  - "cmake --build $D/host-me --target me_boot me_world amr_body_cook amr_unit_tests"
  - "(cd $D/host-me && ME_DATA_ROOT=$D ME_AUDIO_DATA_ROOT=$D ME_AUDIO_BANKS=$D/wt-audio-out ./amr_unit_tests)"
  - "cd $D && bash reports/me-j3-stamp.sh $FRESH_STAGE"
  - "cd $D && python3 -B ../MirrorsEdge-PSVita/tools/me_check_input.py host-me/me_world $FRESH_STAGE world-integrated-1"
  - "cmake --build $D/vita-me --target me_vita.vpk-vpk"
---

Integrate the boot and display/audio branches after fa815bc. Preserve the
unstamped path and fixed views. Verify both languages against raw data, 13
AMB1 hits and no misses; stage fresh sidecars after every core change.
Check the actual tutorial mix for nonzero stereo PCM, not only cue requests.
Own the port across prepare, start and rendering, with a single audio tick.
Draw the HUD in the display pass. Retire GPU reads before rewriting spans;
pause must freeze world time without stopping output. Do not invent
tutorial events, play a test tone or silently drop a failed bind.
The first real-mix probe produced zero nonzero samples out of 320000:
81 autoplay components stole the 32-slot pool from the player. Keep the
budget, spatialization rules and other game profiles unchanged. Check
audibility at spawn and delayed entry into an ambient's authored radius.
Count non-silent content grains accepted by the physical port separately
from mixer deliveries. Preserve the existing fixed-camera exit control.

Do not write into other worktrees. Never deploy during someone else's
reservation. Stop on mismatched title, source hashes or a new dump. Keep
hardware cadence, playback and progression unverified until a reserved run.
