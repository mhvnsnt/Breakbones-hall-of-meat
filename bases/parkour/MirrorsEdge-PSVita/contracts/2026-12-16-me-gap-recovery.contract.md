---
task: me-gap-recovery
date: 2026-12-16
status: active
scope_globs: ["src/core/{me_world,audio_runtime}.*", "src/vita/{me_characters,scene_app,me_main}.*", "tools/me_world.cpp", "docs/ME_*.md"]
forbidden_globs: ["**/*.upk", "**/*.vpk", "**/*.vsk", "**/*.alc", "**/*.amb"]
test_commands:
  - "cmake --build $D/host-me --target me_world me_parkour_probe amr_unit_tests me_boot amr_body_cook me_cook_collision"
  - "cd $D && ME_AUDIO_BANKS=wt-audio-out ME_CHARACTER_DIR=me-live-pack-1/characters host-me/me_world $PACK $ALC world-integrated-1/scene/SP00.vsc --intro"
  - "cd $D/host-me && ME_DATA_ROOT=$D ME_AUDIO_DATA_ROOT=$D ME_AUDIO_BANKS=$D/wt-audio-out ./amr_unit_tests"
  - "cmake --build $D/vita-me --target me_vita.vpk-vpk"
---

Continue me-natural-intro beyond the manual checkpoint. Reproduce a missed
jump with just the pad. Require a real fall, a reset, a playable first course
with its French hint and no VM, native or asset errors. Do not move the pawn,
start a challenge, suppress a failed dispatch or synthesize a prompt.

Course5: host me-fall1 and the device both failed in ClearActivateTutorialMessages
on GetSceneClient. The first landing was warm; entering WindHard during the
fall starved one grain and inserted seven more while priming. Celeste's reveal
raised skinning from about 9 to 22 ms. Keep audio radius rules and animation
intact, retain the render barrier and measure movement separately from pauses.

Check the actual device after the host replay and the full suite. Require
verified code/data, zero new dumps, zero audio errors/drops/shortages and at
least 30 FPS in motion. Report any misses and actual challenge coverage.
Respect the shared-slot, backup, stop and release rules in me-natural-intro.
SP01 is out of scope until the entire tutorial passes on hardware.
