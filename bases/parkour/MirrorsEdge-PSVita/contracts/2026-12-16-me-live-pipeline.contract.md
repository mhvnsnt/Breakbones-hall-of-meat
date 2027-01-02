---
task: me-live-pipeline
date: 2026-12-16
status: active
scope_globs: ["src/vita/scene_app.cpp", "src/vita/me_characters.*", "src/vita/me_hud_gxm.*", "tools/me_world.cpp", "tests/unit/test_me_vita_glue.cpp", "docs/ME_*"]
forbidden_globs: ["src/core/**", "**/*.vpk", "**/*.upk", "**/*.vtex", "**/*.vsk"]
test_commands:
  - "cmake --build $D/host-me --target me_world amr_unit_tests"
  - "cd $D/host-me && ME_DATA_ROOT=$D ME_AUDIO_BANKS=$D/wt-audio-out ./amr_unit_tests"
  - "cd $D && ME_CHARACTER_DIR=me-live-pack-1/characters ME_AUDIO_BANKS=wt-audio-out host-me/me_world me-live-pack-1 me-park1-alc world-integrated-1/scene/SP00.vsc --play"
  - "cmake --build $D/vita-me --target me_vita.vpk-vpk"
---

Use the same installed data and camera as cast1 (3647 frames / 141.54 s,
25.8 FPS, 9.1 ms skin). Standard pad polling must see Vita L/R, not the
Ext2 masks. Verify jump and crouch/slide on hardware. Overlap the next
simulation tick with at most one immutable render snapshot, without
changing geometry, pose, normals, audio cadence or GPU retirement. The
render job may not read the VM, world, player, HUD model or live tree.
Join before snapshot reuse and teardown, including error exits.

Measure physical frame intervals and full elapsed FPS with movement, not
paused/menu samples. Stop on unexpected binaries, a new dump or changed
reservation. Restore clocks, verify LiveArea and release before host work.
