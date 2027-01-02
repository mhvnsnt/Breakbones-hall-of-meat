---
task: me-sp00-integration
date: 2026-12-16
status: active
scope_globs: ["CMakeLists.txt", "docs/ME*.md", "contracts/2026-12-16-me-sp00-integration.contract.md", "tools/me_cook_*", "tools/me_world.cpp", "src/core/me_*", "src/core/material.*", "src/core/audio_data.*", "src/vita/me_*", "src/vita/scene_app.*", "src/vita/audio_out.*", "tests/unit/test_me_*"]
forbidden_globs: ["src/run/**", "**/*.upk", "**/*.vtex", "**/*.vsc", "**/*.vpk", "**/*.alc"]
test_commands:
  - "git diff --check f93a482"
  - "cmake --build $D/host-me --target me_cook_collision me_cook_scene me_cook_audio me_cook_characters me_world amr_unit_tests"
  - "(cd $D/host-me && D=$D ME_AUDIO_DATA_ROOT=$D ME_AUDIO_BANKS=$D/wt-audio-out ./amr_unit_tests)"
  - "$D/host-me/me_cook_collision $D $OUT/collision"
  - "$D/host-me/me_world $D $OUT/collision $OUT/scene/SP00.vsc --play"
  - "python3 tools/me_check_input.py $D/host-me/me_world $D $OUT"
  - "cmake --build $D/vita-me --target me_vita.vpk-vpk"
---

# Goal
Integrate the three completed PC asset branches onto the live view, without
changing any other checkout. Re-cook SP00 collision into a fresh directory.
Use the supplied GOG assets outside Git, including the cutout scene, French
audio and both first-person body parts. Preserve the existing benchmark.

# Constraints
- Merge the reviewed tips 14600fd, 3aebd7c and 78aa373 (4e50498 already
  integrated). Keep all CMake targets and tests if adjacent edits overlap.
- Use OUT/scene for the prepared wt-vis-hud-out/sp00 content. Never change
  another worktree's build directory or discard its data.
- Do not invent prompts, play arbitrary sounds or animate a demo pawn as
  a substitute for running the tutorial scripts. Distinguish bank readiness,
  audible output, pose evaluation and rendered meshes.
- A device trial requires exclusive reservation, known originals and
  verified readback. Only MEDGE0001 and ux0:data/MirrorsEdge may change. Stop on a
  new dump, unexpected device state, lost lock or unknown prior asset.
- Report remaining gaps and separate host and physical measurements.

## Host evidence
`reports/me-j3-int1-*`: 1145 passing cases with both languages and retail
skeletal data. Seven maps and 62 trigger volumes re-cooked (12066105 bytes).
The merged scene resolved 29/29 actors. The 60-tick startup and 212-tick
two-process replay passed. This does not test display or audio output.
