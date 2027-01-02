---
task: me-natural-intro
date: 2026-12-16
status: active
scope_globs: ["src/core/{me_*,kismet*,actor_collision*,audio_runtime*}", "src/vita/{scene_app,me_audio_bridge,me_main}.*", "tools/me_*.cpp", "tests/unit/test_me_*.cpp", "docs/ME_*.md"]
forbidden_globs: ["**/*.upk", "**/*.vpk", "**/*.vsk", "**/*.alc", "**/*.amb"]
test_commands:
  - "cmake --build $D/host-me --target me_world me_parkour_probe amr_unit_tests me_boot amr_body_cook me_cook_collision"
  - "cd $D/host-me && ME_DATA_ROOT=$D ME_AUDIO_BANKS=$D/wt-audio-out ./amr_unit_tests"
  - "cd $D && ME_AUDIO_BANKS=wt-audio-out host-me/me_world $PACK $ALC world-integrated-1/scene/SP00.vsc --intro"
  - "cmake --build $D/vita-me --target me_vita.vpk-vpk"
---

Start the supplied SP00 session normally. Follow the authored remote events,
timings, checkpoint rules and controller edges into the first playable track.
No direct challenge activation, pawn placement, fake checkmarks, message
injection or elapsed-time shortcut. Preserve the independent pad replay and
other profiles. Integrate the completed parkour changes on the same input path.

Baseline: `reports/me-intro-base.log` stays Waiting after Matinee FadeOut.
An isolated activation of challenge 36 gets a French prompt but not completion.
Require a host replay using only neutral and actual pad inputs, with the
localized prompt and a movement-dependent change, zero VM errors and missing
natives. Rebuild both languages' AMB1 and ALC3 with the final core revision.

Before device work confirm the shared slot, title, backups, content and hashes.
Measure elapsed FPS, movements, actual prompts, nonzero audio, shortages,
drops and presentation errors. Do not mask pauses, underruns or bad frames.
Stop on a changed reservation, unknown installed code or a new dump. Restore
clocks, verify closure and release before host edits. Do not infer full
tutorial, dialogue or campaign coverage from these checks.
