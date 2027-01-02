cmake_minimum_required(VERSION 3.16)

# Host build (tests and tools):   cmake -S . -B build/host && cmake --build build/host
# Vita build:                     cmake -S . -B build/vita -DAMR_VITA=ON  (needs VITASDK)
option(AMR_VITA "Build the PS Vita app with VitaSDK" OFF)
option(AMR_VITA_PS3_DATA "Use an isolated ux0:data/amr-ps3 installation on Vita" OFF)
option(ME_AUTO_PLAYER "Enable file-driven Flight QA on Vita" OFF)
option(ME_VITA "Build only the Mirror's Edge application with VitaSDK" OFF)
if(ME_VITA)
  if(AMR_VITA_PS3_DATA)
    message(FATAL_ERROR "ME_VITA cannot use the PS3 data profile")
  endif()
  set(AMR_VITA ON)
endif()
# Measurement only: the pre-determinism baseline (platform libm and the
# compiler's default FMA contraction). Never use it for host/Vita comparisons.
option(AMR_DET_BASELINE "Build the non-deterministic baseline for timing" OFF)
# Compiler trials. Each must give the same game, bit for bit: no fast-math, and
# -ffp-contract=off holds at the link too.
option(AMR_NO_MATH_ERRNO "Math functions need not set errno: a square root is one instruction" OFF)
option(AMR_INLINE_SQRT "Inline detmath::sqrt" OFF)
option(AMR_LTO "Optimise across the source files at the link" OFF)

if(AMR_VITA)
  if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    if(DEFINED ENV{VITASDK})
      set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain")
    else()
      message(FATAL_ERROR "VITASDK is not set")
    endif()
  endif()
endif()

project(amr_vita C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(AMR_NO_MATH_ERRNO)
  add_compile_options(-fno-math-errno)
endif()
if(AMR_LTO)
  if(AMR_DET_BASELINE)
    message(FATAL_ERROR "AMR_LTO needs the deterministic build")
  endif()
  include(CheckIPOSupported)
  check_ipo_supported(LANGUAGES CXX)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
  # Code is generated at the link: repeat what the sources are compiled with.
  add_link_options(-ffp-contract=off)
  if(AMR_NO_MATH_ERRNO)
    add_link_options(-fno-math-errno)
  endif()
  if(AMR_VITA)
    add_link_options(-mcpu=cortex-a9)
  endif()
  # One link takes several gigabytes and all the cores.
  set_property(GLOBAL APPEND PROPERTY JOB_POOLS lto_link=1)
  set(CMAKE_JOB_POOL_LINK lto_link)
endif()

# Host only: every load and store reports to tools/me_cache_model.cpp. Build only me_auto_player with it.
option(ME_CACHE_MODEL "Count the data cache misses of the console on a route" OFF)
if(ME_CACHE_MODEL)
  add_compile_definitions(ME_CACHE_MODEL=1)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fsanitize-coverage=func,inline-8bit-counters,trace-loads,trace-stores>)
  set_source_files_properties(tools/me_cache_model.cpp PROPERTIES COMPILE_OPTIONS
    -fno-sanitize-coverage=func,inline-8bit-counters,trace-loads,trace-stores)
endif()
set(AMR_CORE_SOURCES
  src/core/package.cpp
  src/core/body_blob.cpp
  src/core/world_snapshot.cpp
  src/core/body_blob_cook.cpp
  src/core/linker.cpp
  src/core/script.cpp
  src/core/props.cpp
  src/core/instance.cpp
  src/core/config.cpp
  src/core/game.cpp
  src/core/vm.cpp
  src/core/vm_fastpath.cpp
  src/core/vm_decoded.cpp
  src/core/vm_trace.cpp
  src/core/natives_core.cpp
  src/core/projectile.cpp
  src/core/natives_engine.cpp
  src/core/natives_kynapse.cpp
  src/core/combat_radius.cpp
  src/core/npc_projectile.cpp
  src/core/clock_bomb.cpp
  src/core/npc_notifies.cpp
  src/core/player.cpp
  src/core/live_camera.cpp
  src/core/detmath.cpp
  src/core/movement.cpp
  src/core/bsp_check.cpp
  src/core/cylinder_check.cpp
  src/core/component_time.cpp
  src/core/find_spot.cpp src/core/octree_order.cpp
  src/core/hull_check.cpp
  src/core/pc_placement.cpp
  src/core/collision.cpp
  src/core/collision_instanced.cpp
  src/core/collision_solids.cpp
  src/core/collision_cook.cpp
  src/core/lz_block.cpp
  src/core/vfs.cpp
  src/core/cache_hash.cpp
  src/core/file_version.cpp
  src/core/actor_collision.cpp
  src/core/mover_push.cpp
  src/core/world.cpp
  src/core/template_copy.cpp
  src/core/ai_arrival.cpp
  src/core/me_native_gaps.cpp
  src/core/me_voice.cpp
  src/core/dead_actors.cpp
  src/core/music_tracks.cpp
  src/core/kismet.cpp
  src/core/matinee.cpp
  src/core/streaming.cpp
  src/core/scenario.cpp
  src/core/checkpoint.cpp
  src/core/checkpoint_store.cpp
  src/core/checkpoint_reflection.cpp
  src/core/checkpoint_runtime.cpp
  src/core/alice_outfit.cpp
  src/core/texture.cpp
  src/core/gxm_swizzle.cpp
  src/core/scene_binding.cpp
  src/core/mesh.cpp
  src/core/material.cpp
  src/core/skelmesh.cpp
  src/core/anim.cpp
  src/core/decode_ahead.cpp
  src/core/animtree.cpp
  src/core/me_body.cpp
  src/core/pose_plan.cpp
  src/core/foot_placement.cpp
  src/core/drawn_poses.cpp
  src/core/natives_anim.cpp
  src/core/audio_data.cpp
  src/core/audio_echo.cpp
  src/core/audio_runtime.cpp
  src/core/scripted_sound.cpp
  src/core/sound_nodes.cpp
  src/core/zone_ambience.cpp
  src/core/thread_layout.cpp
  src/core/audio_prefetch.cpp
  src/core/audio_stream.cpp
  src/core/natives_audio.cpp
  src/core/ui_runtime.cpp
  src/core/ui_layout.cpp
  src/core/ui_staging.cpp
  src/core/ui_bridge.cpp
  src/core/natives_gfx.cpp
)

# Shared cooked data contract. Keep sorted and classify new format files in
# tests/tool/test_cooked_revision.py. See docs/engine/format-cooked-file-identity.md.
set(AMR_CACHE_INPUTS
  src/core/anim.cpp
  src/core/anim.h
  src/core/anim_sampling.h
  src/core/animtree.h
  src/core/async_level_loader.cpp
  src/core/async_level_loader.h
  src/core/async_package_loader.cpp
  src/core/async_package_loader.h
  src/core/body_blob.cpp
  src/core/body_blob.h
  src/core/body_blob_cook.cpp
  src/core/body_blob_cook.h
  src/core/bsp_check.cpp
  src/core/bsp_check.h
  src/core/cache_hash.cpp
  src/core/cache_hash.h
  src/core/collision.cpp
  src/core/collision.h
  src/core/collision_cook.cpp
  src/core/collision_cook.h
  src/core/collision_instanced.cpp
  src/core/collision_instanced.h
  src/core/collision_revision.h.in
  src/core/collision_solids.cpp
  src/core/collision_solids.h
  src/core/config.cpp
  src/core/config.h
  src/core/detmath.cpp
  src/core/detmath.h
  src/core/field_row.h
  src/core/file_version.cpp
  src/core/file_version.h
  src/core/gxm_swizzle.cpp
  src/core/gxm_swizzle.h
  src/core/hull_check.cpp
  src/core/hull_check.h
  src/core/instance.cpp
  src/core/instance.h
  src/core/inverse_sqrt_table.h
  src/core/kismet.h
  src/core/level_collision.cpp
  src/core/level_collision.h
  src/core/level_stream_gate.h
  src/core/linker.cpp
  src/core/linker.h
  src/core/literal.h
  src/core/lz_block.cpp
  src/core/lz_block.h
  src/core/material.cpp
  src/core/material.h
  src/core/matinee.h
  src/core/me_beam.h
  src/core/me_campaign.cpp
  src/core/me_campaign.h
  src/core/me_exposure.h
  src/core/me_level_factories.h
  src/core/me_light.h
  src/core/me_material_params.h
  src/core/me_matinee.h
  src/core/me_mesh_bodies.h
  src/core/me_mirror.h
  src/core/me_placement.h
  src/core/me_post.h
  src/core/me_runtime.cpp
  src/core/me_runtime.h
  src/core/me_scene_lamps.cpp
  src/core/me_scene_lamps.h
  src/core/me_sp01.cpp
  src/core/me_sp01.h
  src/core/me_title.cpp
  src/core/me_title.h
  src/core/me_waves.h
  src/core/me_world.cpp
  src/core/me_world.h
  src/core/mesh.cpp
  src/core/mesh.h
  src/core/name_block.h
  src/core/names.h
  src/core/native_retention.cpp
  src/core/native_retention.h
  src/core/object_path_match.h
  src/core/object_set.h
  src/core/objects.h
  src/core/octree_order.cpp
  src/core/octree_order.h
  src/core/package.cpp
  src/core/package.h
  src/core/package_load_context.h
  src/core/package_path.h
  src/core/particle_source.h
  src/core/pc_placement.cpp
  src/core/pc_placement.h
  src/core/post_grade.h
  src/core/props.cpp
  src/core/props.h
  src/core/scene_binding.cpp
  src/core/scene_binding.h
  src/core/script.cpp
  src/core/script.h
  src/core/skelmesh.cpp
  src/core/skelmesh.h
  src/core/stream.h
  src/core/template_copy.cpp
  src/core/template_copy.h
  src/core/texture.cpp
  src/core/texture.h
  src/core/ue_math.h
  src/core/vfs.cpp
  src/core/vfs.h
  src/core/vm.h
  src/core/world.cpp
  src/core/world.h
  src/core/world_snapshot.cpp
  src/core/world_snapshot.h
  src/host/amr_body_cook.cpp
  src/host/amr_meshes.cpp
  src/host/bc1_encode.h
  src/host/bc3_alpha.h
  src/host/irradiance_bake.cpp
  src/host/irradiance_bake.h
  src/host/me_aircraft.h
  src/host/me_view_material.h
  src/host/scene_material.h
  src/vita/added_light.h
  src/vita/beam_sides.h
  src/vita/camera.cpp
  src/vita/camera.h
  src/vita/draw_reach.h
  src/vita/level_pack.cpp
  src/vita/level_pack.h
  src/vita/level_resident.cpp
  src/vita/level_resident.h
  src/vita/light_storage.h
  src/vita/lightmap_math.h
  src/vita/me_scene_material.h
  src/vita/mirror_file.h
  src/vita/npc_light.cpp
  src/vita/npc_light.h
  src/vita/pc_post_math.h
  src/vita/post_lut.h
  src/vita/post_slots.h
  src/vita/scene_batch.cpp
  src/vita/scene_batch.h
  src/vita/scene_file.cpp
  src/vita/scene_file.h
  src/vita/scene_lod.cpp
  src/vita/scene_lod.h
  src/vita/scene_lod_stream.cpp
  src/vita/scene_lod_stream.h
  src/vita/scene_qualification.h
  src/vita/scene_storage.h
  src/vita/scene_worn.h
  src/vita/second_view.h
  src/vita/surface_effect.h
  src/vita/texture_layout.h
  src/vita/texture_pack.cpp
  src/vita/texture_pack.h
  src/vita/water_sheet.h
  third_party/meshoptimizer/allocator.cpp
  third_party/meshoptimizer/meshoptimizer.h
  third_party/meshoptimizer/simplifier.cpp
  tools/body_blob_format.py
  tools/chapter_argument.h
  tools/collision_cook_format.py
  tools/diffuse_budget.h
  tools/level_budget.h
  tools/level_collision_format.py
  tools/me_ad_material.h
  tools/me_animation_pack.h
  tools/me_beam_material.h
  tools/me_cook_assets.cpp
  tools/me_cook_characters.cpp
  tools/me_cook_collision.cpp
  tools/me_cook_scene.cpp
  tools/me_decal_cook.h
  tools/me_diffuse_material.h
  tools/me_lightmaps.h
  tools/me_mark_cook.h
  tools/me_material_parameters.h
  tools/me_material_states.h
  tools/me_mirror_cook.h
  tools/me_mirror_material.h
  tools/me_mirror_pack.cpp
  tools/me_mirror_rows.h
  tools/me_mover_light.h
  tools/me_pack_container.cpp
  tools/me_pack_textures.cpp
  tools/me_scene_writer.h
  tools/me_screens.h
  tools/me_sky.h
  tools/me_sp01_cook.cpp
  tools/me_spread_layer.h
  tools/me_stream_cook.cpp
  tools/me_stream_pack.cpp
  tools/me_strip_door.h
  tools/me_strip_upk.cpp
  tools/me_surface_effect.h
  tools/me_texture_sample.h
  tools/me_water_sheet.h
  tools/me_waves_material.h
  tools/me_wire_mesh.h
  tools/me_worn_materials.h
  tools/packed_image.h
  tools/scene_chunk_cook.h
  tools/scene_lod_build.cpp
  tools/scene_lod_cook.h
  tools/scene_weld.h
  tools/upk_stripper.h
)
set(AMR_CACHE_REVISION_INPUT "")
foreach(input IN LISTS AMR_CACHE_INPUTS)
  set(path "${CMAKE_CURRENT_SOURCE_DIR}/${input}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
  file(SHA256 "${path}" digest)
  string(APPEND AMR_CACHE_REVISION_INPUT "${input}:${digest}\n")
endforeach()
string(SHA256 AMR_COLLISION_REVISION "${AMR_CACHE_REVISION_INPUT}")
set(AMR_NRM_COOKER "${CMAKE_CURRENT_SOURCE_DIR}/src/host/amr_native_retention_cook.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AMR_NRM_COOKER}")
file(SHA256 "${AMR_NRM_COOKER}" AMR_NRM_COOKER_HASH)
# Preserve the published v0.0.4 identity only for the byte-checked 00.05 inputs.
# A change to either the format sources or the retention cooker must stop OTA.
if(AMR_COLLISION_REVISION STREQUAL "871534f6ccadad56fed1280c1feb86eadcddb70c75e27a37e2d88ea1e29a9ed7"
   AND AMR_NRM_COOKER_HASH STREQUAL "3e63c792b44608b700774019d29cf3a849e0d61cdebbe4ed5c4536cb7758c93d")
  set(AMR_COLLISION_REVISION "b6ccb7521dc31c44a1e5b564dfb0df7f024695b9fc10913ebd7d51d679c15f71")
endif()
string(SHA256 AMR_NATIVE_RETENTION_REVISION "${AMR_COLLISION_REVISION}${AMR_NRM_COOKER_HASH}")
# EE's optional att22 A/B consumes the owner's exact immutable baseline pack.
# Enable only after the retained host recook proves identical cache payloads.
option(AMR_ATT22_CACHE_AB "Accept the audited att22 cache revision for the EE A/B" OFF)
set(ME_TRIAL_REVISION "" CACHE STRING "Private ME trial only: one installed AMB1/ALC sample revision")
set(ME_TRIAL OFF)
if(NOT ME_TRIAL_REVISION STREQUAL "")
  string(LENGTH "${ME_TRIAL_REVISION}" trial_length)
  if(NOT trial_length EQUAL 64 OR NOT ME_TRIAL_REVISION MATCHES "^[0-9a-f]+$"
     OR (AMR_VITA AND NOT ME_VITA) OR AMR_ATT22_CACHE_AB)
    message(FATAL_ERROR "ME_TRIAL_REVISION needs one 64-digit lowercase hex revision and a host or ME build")
  endif()
  set(ME_TRIAL ON)
endif()
set(AMR_ATT22_CACHE_REVISION "")
if(AMR_ATT22_CACHE_AB)
  set(AMR_ATT22_CACHE_REVISION "c6d31bf8836166a9bf850845424756f7beaa8be6523ee7b65ffe8a759c636e29")
endif()
# The W2 preparation change preserves the on-disk ALC keys and all validation
# of the two audited sealed revisions. Scope the AMB1/NRM1/receipt revision aliases
# to this exact set of core inputs so a subsequent core edit cannot silently
# inherit the compatibility exception. Global ACC and save-slot checks remain
# on the current revision, and new artifacts are emitted with that revision.
if(AMR_COLLISION_REVISION STREQUAL "5dea2d087be13eb9c5db43bcc44eabaef9faddc9d9bf4c723cbcbed7c5dda2cf")
  set(AMR_PREPARE_BASE_CORE "6eb11714b16cbf0e56132a32cfe0165358d3ece676e10a7a0b6ac106125a09ac")
  set(AMR_PREPARE_GATE_CORE "52c38dc9a4994dc023b9d2dc1e40d25c4ebd5c9ccfdc54dd934cdf342ef0cf8c")
  if(AMR_NATIVE_RETENTION_REVISION STREQUAL "a0f88928a39b05327001635f4f942f946fa1ae1551d67ddc7c94b965e88ce63e")
    set(AMR_PREPARE_BASE_NRM "df3b22cc4a03bbe5fe98d5b5886695991844329f49bf486e76540b5f62d0644d")
    set(AMR_PREPARE_GATE_NRM "a446c6fc78e2abbf898f08289f1d06b98ec89bb60bee75cceba44fa76ee98a67")
  endif()
endif()
configure_file(src/core/collision_revision.h.in generated/collision_revision.h @ONLY)

list(APPEND AMR_CORE_SOURCES src/core/level_collision.cpp src/core/particle_image.cpp
  src/core/particle_program.cpp src/core/particle_life.cpp src/core/particle_visual.cpp src/core/particle_look.cpp src/core/me_decal_marks.cpp
  src/core/particle_collision.cpp)
list(APPEND AMR_CORE_SOURCES src/core/async_level_loader.cpp)
list(APPEND AMR_CORE_SOURCES src/core/async_package_loader.cpp src/core/native_retention.cpp)

list(APPEND AMR_CORE_SOURCES
  src/core/weapon_contact.cpp
  src/core/nav/decode.cpp src/core/nav/geometry.cpp
  src/core/nav/search.cpp src/core/nav/movement_port.cpp
  src/core/sphinx/image.cpp src/core/sphinx/compiler.cpp src/core/sphinx/runner.cpp
  src/core/sphinx/fight.cpp src/core/sphinx/motion.cpp src/core/sphinx/world_service.cpp)

add_library(amr_core STATIC ${AMR_CORE_SOURCES} third_party/stb_vorbis_amr.c)
target_sources(amr_core PRIVATE src/core/me_runtime.cpp src/core/me_world.cpp src/core/me_player.cpp
  src/core/me_training.cpp src/core/me_matinee.cpp src/core/me_runner_vision.cpp src/core/me_scene_lamps.cpp src/core/morph.cpp src/core/character_light.cpp src/core/me_navigation.cpp src/core/me_nav_octree.cpp
  src/core/me_path.cpp src/core/me_ai.cpp src/core/me_cover.cpp src/core/face_anim.cpp src/core/me_ragdoll.cpp src/core/me_rigid_body.cpp src/core/me_body_pairs.cpp src/core/me_force_field.cpp src/core/me_factories.cpp src/core/me_helicopter.cpp
  src/core/me_helicopter_route.cpp
  src/core/me_fade.cpp src/core/me_weapon_tick.cpp src/core/me_hud_effects.cpp src/core/me_hud_sparks.cpp src/core/me_screen_light.cpp src/core/me_flare.cpp src/core/me_hud.cpp src/core/me_popup.cpp src/core/me_ui_pack.cpp src/core/me_menus.cpp src/core/me_films.cpp src/core/screen_film.cpp src/core/me_title.cpp src/core/me_save.cpp src/core/me_language.cpp src/core/me_texts.cpp src/core/card_writer.cpp src/core/me_parkour.cpp src/core/screen_ink.cpp
  src/core/me_campaign.cpp src/core/me_sp01.cpp)
# The interface of the PC game: base_*, data_* and widget_* files.
file(GLOB AMR_UI_SOURCES CONFIGURE_DEPENDS "src/core/ui/*.cpp")
target_sources(amr_core PRIVATE ${AMR_UI_SOURCES})
target_sources(amr_core PRIVATE src/core/me_ladder.cpp src/core/crowd.cpp)
target_sources(amr_core PRIVATE src/core/me_swing.cpp src/core/me_zipline.cpp)
if(NOT AMR_VITA)
  target_sources(amr_core PRIVATE src/core/script_profile.cpp)
endif()
target_include_directories(amr_core PUBLIC src)
if(NOT AMR_VITA)
  option(AMR_FIGHT_DIAGNOSTICS "Build host Sphinx tracing and timing" ON)
  if(AMR_FIGHT_DIAGNOSTICS)
    target_compile_definitions(amr_core PRIVATE AMR_FIGHT_DIAGNOSTICS)
  endif()
endif()
target_include_directories(amr_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
# Faults that tests put back (src/core/test_switch.h). On the console only a trial program may have them.
if(AMR_VITA)
  # Newlib exposes funopen for BSD-visible builds only.
  set_source_files_properties(src/core/vfs.cpp PROPERTIES COMPILE_DEFINITIONS _DEFAULT_SOURCE)
  option(AMR_TEST_SWITCHES "Compile the faults that tests put back" OFF)
else()
  option(AMR_TEST_SWITCHES "Compile the faults that tests put back" ON)
endif()
if(AMR_TEST_SWITCHES)
  target_compile_definitions(amr_core PUBLIC AMR_TEST_SWITCHES)
endif()
if(NOT AMR_VITA)
  target_compile_definitions(amr_core PUBLIC AMR_WORK_COUNTS)  # src/core/work_counts.h
endif()
if(NOT MSVC)
  target_compile_options(amr_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
  if(AMR_DET_BASELINE)
    target_compile_definitions(amr_core PRIVATE AMR_DETMATH_STDLIB)
  else()
    # Determinism: host clang contracts by default (-ffp-contract=on) and GCC
    # for ARM uses fast, so the same float expression rounds differently. The
    # pawn move, collision and Kismet math must drop FMA on both. PUBLIC: the
    # header-inline math is also instantiated in every target that links
    # amr_core, and the linker may keep any of those copies.
    target_compile_options(amr_core PUBLIC -ffp-contract=off)
  endif()
  if(AMR_INLINE_SQRT)
    target_compile_definitions(amr_core PUBLIC AMR_INLINE_SQRT)
  endif()
  # The collision parsers must drop the same degenerate triangles on the host
  # and the Vita: no fused multiply-add contraction in the geometry math.
  set_source_files_properties(src/core/collision.cpp src/core/collision_instanced.cpp src/core/bsp_check.cpp src/core/hull_check.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

# Render-only workers are also linked by the real-data host proof/benchmark.
set(AMR_SKIN_WORKERS 3 CACHE STRING "Skin participants including main (1..3)")
add_library(amr_skin STATIC src/vita/skin_workers.cpp)
target_sources(amr_skin PRIVATE src/vita/frame_pipeline.cpp src/vita/frame_probe.cpp src/vita/gpu_scenes.cpp src/vita/skin_kernel.cpp
               src/vita/me_mesh_level.cpp src/vita/me_crowd_draw.cpp src/vita/me_mark_draw.cpp src/vita/mesh_shapes.cpp src/vita/body_shadow.cpp)
target_link_libraries(amr_skin PUBLIC amr_core)
target_compile_definitions(amr_skin PUBLIC AMR_SKIN_WORKERS=${AMR_SKIN_WORKERS})
if(AMR_VITA)
  target_compile_options(amr_skin PRIVATE -mcpu=cortex-a9)
  # Scheduling before register allocation spills the palette of the
  # four-vertex loop: 124 instructions instead of 113. The later pass stays.
  # Kept out of the link-time pass, which would compile it again.
  set_source_files_properties(src/vita/skin_kernel.cpp PROPERTIES COMPILE_OPTIONS "-fno-schedule-insns;-fno-lto")
else()
  target_sources(amr_skin PRIVATE src/vita/alice_file.cpp)
  find_package(Threads REQUIRED)
  target_link_libraries(amr_skin PUBLIC Threads::Threads)
endif()

if(AMR_VITA)
  # The Vita app runs the whole core: package reader, linker, instance
  # properties, config, VM, natives and world, plus the M3 GXM scene renderer.
  include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
  # The SDK toolchain leaves the CPU model at the generic ARMv7 default. The
  # Vita's Cortex-A9 core (444 MHz, 32 KB L1, in-order) wants the A9 model:
  # its scheduler, the VFPv3/NEON unit as the toolchain already selects it,
  # and 32-bit Thumb-2. Host builds never enter this branch.
  target_compile_options(amr_core PRIVATE -mcpu=cortex-a9)
  if(AMR_VITA_PS3_DATA)
    target_compile_definitions(amr_core PUBLIC AMR_VITA_PS3_DATA=1)
  endif()
  set(vita_scene_sources src/vita/scene_app.cpp src/vita/render.cpp src/vita/particle_render.cpp
    src/vita/scene_file.cpp src/vita/camera.cpp src/vita/npc_light.cpp src/vita/npc_cull.cpp
    src/vita/skin_ring.cpp src/vita/crowd_render.cpp src/vita/mark_render.cpp src/vita/gpu_timing.cpp src/vita/gpu_scenes_gxm.cpp src/vita/scene_batch.cpp src/vita/render_light.cpp src/vita/render_uber.cpp src/vita/render_pipeline.cpp src/vita/render_cheap.cpp src/vita/render_cheap_grade.cpp src/vita/render_hit.cpp src/vita/render_second.cpp src/vita/render_surfaces.cpp src/vita/render_mirror.cpp src/vita/render_reflections.cpp src/vita/render_flare.cpp src/vita/render_over.cpp)
  if(ME_VITA)
    set(vita_app me_vita)
    set(ME_VITA_APP_VER "00.05" CACHE STRING "Mirror's Edge APP_VER (NN.NN)")
    if(NOT ME_VITA_APP_VER MATCHES "^[0-9][0-9][.][0-9][0-9]$" OR ME_VITA_APP_VER STREQUAL "00.00")
      message(FATAL_ERROR "ME_VITA_APP_VER must be a nonzero NN.NN")
    endif()
    set(ME_VITA_UPDATER "AUTO" CACHE STRING "Native startup updater (AUTO, ON or OFF)")
    set_property(CACHE ME_VITA_UPDATER PROPERTY STRINGS AUTO ON OFF)
    if(NOT ME_VITA_UPDATER MATCHES "^(AUTO|ON|OFF)$")
      message(FATAL_ERROR "ME_VITA_UPDATER must be AUTO, ON or OFF")
    endif()
    if(ME_VITA_UPDATER AND NOT ME_AUTO_PLAYER AND NOT ME_TRIAL AND NOT AMR_TEST_SWITCHES)
      add_subdirectory(src/vita/updater)
    endif()
    add_executable(me_vita src/vita/me_main.cpp ${vita_scene_sources})
    target_compile_definitions(me_vita PRIVATE ME_VITA_APP_VER="${ME_VITA_APP_VER}")
    if(TARGET me_updater)
      target_compile_definitions(me_vita PRIVATE ME_VITA_UPDATER=1)
      set(ME_UPDATER_FILE FILE "${CMAKE_CURRENT_BINARY_DIR}/src/vita/updater/updater.self" updater.self)
    endif()
    if(ME_AUTO_PLAYER)
      target_compile_definitions(me_vita PRIVATE ME_AUTO_PLAYER=1)
    endif()
    target_sources(me_vita PRIVATE src/vita/me_hud_gxm.cpp src/vita/me_ui_gxm.cpp src/vita/me_menu_draw.cpp src/vita/me_film_gxm.cpp src/vita/me_screen_films.cpp src/vita/me_loading_film.cpp src/vita/me_title_city.cpp src/vita/me_audio_bridge.cpp src/vita/audio_out.cpp)
    target_sources(me_vita PRIVATE src/vita/alice_file.cpp src/vita/me_characters.cpp
      src/vita/sp00_celeste_fallback.cpp)
    target_sources(me_vita PRIVATE src/vita/level_pack.cpp src/vita/level_resident.cpp src/vita/me_sp01_vita.cpp src/vita/texture_pack.cpp
      src/vita/scene_texture_stream.cpp src/vita/probes.cpp src/vita/lock_waits.cpp)
    target_link_options(me_vita PRIVATE -Wl,--wrap=sceKernelLockLwMutex)
    target_compile_definitions(amr_core PUBLIC ME_VITA=1)
    target_compile_options(amr_core PRIVATE -ffunction-sections -fdata-sections)
    target_compile_options(me_vita PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(me_vita PRIVATE -Wl,--gc-sections)
  else()
    set(vita_app amr_vita)
    add_executable(amr_vita src/vita/main.cpp ${vita_scene_sources} src/vita/alice_file.cpp
      src/vita/game_app.cpp src/vita/audio_out.cpp src/vita/npc_file.cpp
      src/vita/combat_visual.cpp src/vita/w1_meeting.cpp)
  endif()
  set(AMR_VITA_HEAP_MIB 272 CACHE STRING "Newlib heap reservation in MiB")
  if(NOT AMR_VITA_HEAP_MIB MATCHES "^[1-9][0-9]*$" OR AMR_VITA_HEAP_MIB GREATER 356)
    message(FATAL_ERROR "AMR_VITA_HEAP_MIB must be an integer from 1 to 356")
  endif()
  target_compile_definitions(${vita_app} PRIVATE AMR_VITA_HEAP_MIB=${AMR_VITA_HEAP_MIB})
  target_compile_options(${vita_app} PRIVATE -mcpu=cortex-a9)
  target_link_libraries(${vita_app} amr_core
    SceDisplay_stub SceCtrl_stub SceSysmodule_stub SceKernelThreadMgr_stub
    SceAppMgr_stub SceIofilemgr_stub SceSysmem_stub SceLibKernel_stub SceGxm_stub
    SceAudio_stub ScePower_stub SceAvPlayer_stub m)
  target_link_libraries(${vita_app} amr_skin ScePerf_stub SceAppUtil_stub)
  # Native sceKernel threads still need GCC's emulated TLS. Weak pthread
  # references alone resolve to zero and silently share every thread_local.
  # Keep every formerly weak gthread reference strong; audit the final ELF.
  target_link_options(${vita_app} PRIVATE
    -Wl,-u,pthread_cancel
    -Wl,-u,pthread_once
    -Wl,-u,pthread_getspecific
    -Wl,-u,pthread_setspecific
    -Wl,-u,pthread_key_create
    -Wl,-u,pthread_key_delete
    -Wl,-u,pthread_mutex_lock
    -Wl,-u,pthread_mutex_unlock
    -Wl,-u,pthread_mutex_init
    -Wl,-u,pthread_mutex_destroy
    -Wl,-u,pthread_cond_wait
    -Wl,-u,pthread_cond_broadcast
  )
  target_link_libraries(${vita_app} pthread)
  if(NOT ME_TRIAL)
    add_custom_command(TARGET ${vita_app} POST_BUILD COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM}
      -DPROGRAM=$<TARGET_FILE:${vita_app}> -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/refuse_test_switches.cmake VERBATIM)
  endif()
  # vita-elf-create appends its SCE data (module info, exports, relocations)
  # to the end of segment 0 and fails if it runs into segment 1. The default
  # script leaves only the gap to the next 64 KiB boundary, which can shrink
  # to a few bytes as code grows. Reserve a full page before the RW segment;
  # the VitaSDK linker script reads __sce_headroom (armvita.x:132).
  target_link_options(${vita_app} PRIVATE -Wl,--defsym=__sce_headroom=0x10000)
  # ATTRIBUTE2=12 is the community convention for the extended-memory budget
  # (365 MiB instead of 256 MiB); the SDK headers do not document the field.
  # Written to the cache so CMake 3.16 and newer both pass it to mksfoex.
  if(ME_VITA AND VITA_MKSFOEX_FLAGS MATCHES "ATTRIBUTE2=" AND
     NOT VITA_MKSFOEX_FLAGS MATCHES "ATTRIBUTE2=12( |$)")
    message(FATAL_ERROR "MEDGE0001 requires ATTRIBUTE2=12")
  endif()
  if(NOT VITA_MKSFOEX_FLAGS MATCHES "ATTRIBUTE2=")
    set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12"
        CACHE STRING "vita-mksfoex flags" FORCE)
  endif()
  if(ME_VITA)
    target_include_directories(me_vita PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    if(ME_TRIAL)
      # Keep the denial marker readable even in an eboot-only release recipe.
      vita_create_self(eboot.bin me_vita UNCOMPRESSED)
    elseif(TARGET me_updater)
      # LoadExec inherits the bubble's permissions for writes to app and appmeta.
      vita_create_self(eboot.bin me_vita UNSAFE)
    else()
      vita_create_self(eboot.bin me_vita)
    endif()
  else()
    vita_create_self(eboot.bin amr_vita UNSAFE)
  endif()
  # A separate LiveArea entry also keeps app0:shaders and the executable
  # independent when both data variants are installed on the same device.
  if(ME_VITA)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cooked.rev" CONTENT "${AMR_COLLISION_REVISION}")
    set(ME_REVISION_FILE FILE "${CMAKE_CURRENT_BINARY_DIR}/cooked.rev" cooked.rev)
    set(AMR_VPK_ID MEDGE0001)
    set(AMR_VPK_NAME "Mirror's Edge")
  elseif(AMR_VITA_PS3_DATA)
    set(AMR_VPK_ID AMRP30001)
    set(AMR_VPK_NAME "AMR PS3 W1")
  else()
    set(AMR_VPK_ID AMRV00001)
    set(AMR_VPK_NAME "AMR runtime probe")
  endif()
  set(ME_LIVEAREA_FILES)
  set(ME_LIVEAREA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/media/livearea" CACHE PATH "Mirror's Edge LiveArea artwork")
  if(ME_VITA AND EXISTS "${ME_LIVEAREA_DIR}/icon0.png")
    set(ME_LIVEAREA_FILES
      FILE "${ME_LIVEAREA_DIR}/icon0.png" sce_sys/icon0.png
      FILE "${ME_LIVEAREA_DIR}/bg.png" sce_sys/livearea/contents/bg.png
      FILE "${ME_LIVEAREA_DIR}/startup.png" sce_sys/livearea/contents/startup.png
      FILE "${ME_LIVEAREA_DIR}/template.xml" sce_sys/livearea/contents/template.xml)
    if(EXISTS "${ME_LIVEAREA_DIR}/pic0.png")
      list(APPEND ME_LIVEAREA_FILES FILE "${ME_LIVEAREA_DIR}/pic0.png" sce_sys/pic0.png)
    endif()
  endif()
  if(ME_VITA)
    file(GLOB uber_programs CONFIGURE_DEPENDS "shaders/uber_*.gxp" "shaders/light_uber_240_*.gxp")
    foreach(program IN LISTS uber_programs)
      get_filename_component(name ${program} NAME)
      list(APPEND ME_SURFACE_FILES FILE ${program} shaders/${name})
    endforeach()
    foreach(shader tex_air_v tex_air_f tex_glass_f tex_eye_shadow_f tex_haze_v tex_haze_f
            tex_beam_v tex_beam_f tex_beam_noise_v tex_beam_noise_f tex_beam_plane_f tex_beam_slow_f tex_beam_noise_slow_f tex_add_f particle_look_v particle_look_mesh_v particle_look_f particle_look2_f particle_look_behind_f particle_look2_behind_f particle_smoke_f particle_smoke2_f particle_join_v particle_join_f particle_clear_f tex_decal_f tex_decal_bright_f grade_direct_f haze_mesh_v haze_mesh_f taps_v glow_f glow_blur_f speed3_v grade_speed_direct_f grade_speed3_direct_f light_speed_direct_f light_speed3_direct_f lens_taps_f lens_blur_f lens_join_f grade_hit_direct_f grade_hit_bare_f taser_field_f grade_taser_direct_f glow_root_f glow_join_f grade_light_direct_f fog_f fog4_f fog2_f grade_light_fog_f light_speed_fog_f light_speed3_fog_f charged_f over_fall_v over_fall_f over_fall_light_f over_scope_f grade_w1_lut_fade_f tex_waves_f tex_mirror_f
            tex_move_lit_v tex_move_vc_v distort_add_v distort_add_f distort_apply_f tex_water_v tex_water_f tex_water_distort_f
            grade_w1_lut_death_f grade_w1_lut_death_flat_f
            glare_gather_f glare_across_f glare_down_f speed_v grade_speed_f grade_light_speed_f
            sun_haze_f grade_light_f grade_light_fade_f grade_light_death_f
            tex_flare_v tex_flare_f tex_flare_two_f hit_v grade_hit_f grade_hit_fade_f grade_hit_death_f hit_taser_v grade_hit_taser_f lens_gather_f lens_across_f lens_down_f
            tex_lit_half_f tex_lit_half_srgb_f tex_reflection_v
            tex_reflection_f tex_reflection_srgb_f tex_reflection_vc_f
            tex_reflection_fresnel_f tex_reflection_srgb_fresnel_f tex_reflection_vc_fresnel_f
            tex_lit_lamp_v tex_vc_lamp_v tex_lit_lamp_f tex_lit_lamp_srgb_f tex_vc_lamp_f tex_emission_v tex_emission_f)
      list(APPEND ME_SURFACE_FILES FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}.gxp shaders/${shader}.gxp)
    endforeach()
    foreach(shader ui_column_f ui_veil_f)  # the interface draws without them, see shaders/README.md
      if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}.gxp)
        list(APPEND ME_SURFACE_FILES FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}.gxp shaders/${shader}.gxp)
      endif()
    endforeach()
  endif()
  if(NOT ME_VITA)
    set(ME_VITA_APP_VER "01.00")
  endif()
  vita_create_vpk(${vita_app}.vpk ${AMR_VPK_ID} eboot.bin VERSION ${ME_VITA_APP_VER} NAME "${AMR_VPK_NAME}"
    ${ME_LIVEAREA_FILES}
    ${ME_UPDATER_FILE}
    ${ME_REVISION_FILE}
    ${ME_SURFACE_FILES}
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_f_opaque.gxp shaders/tex_f_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_f_opaque.gxp shaders/tex_lit_f_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_f_lean_opaque.gxp shaders/tex_lit_f_lean_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_f_post_opaque.gxp shaders/tex_lit_f_post_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_f_nograde_opaque.gxp shaders/tex_lit_f_nograde_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_f_opaque.gxp shaders/tex_char_f_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_f_lean_opaque.gxp shaders/tex_char_f_lean_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_f_post_opaque.gxp shaders/tex_char_f_post_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_f_nograde_opaque.gxp shaders/tex_char_f_nograde_opaque.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/particle_v.gxp shaders/particle_v.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/particle_f.gxp shaders/particle_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/particle_subuv_f.gxp shaders/particle_subuv_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_v.gxp shaders/tex_v.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_vc_v.gxp shaders/tex_vc_v.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_f.gxp shaders/tex_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_v.gxp shaders/tex_lit_v.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_f.gxp shaders/tex_lit_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_v.gxp shaders/tex_char_v.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_f_nograde.gxp shaders/tex_lit_f_nograde.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_f_nograde.gxp shaders/tex_char_f_nograde.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_f_lean.gxp shaders/tex_lit_f_lean.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_f_lean.gxp shaders/tex_char_f_lean.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_screen_f.gxp shaders/tex_screen_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_paint_v.gxp shaders/tex_paint_v.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_paint_f.gxp shaders/tex_paint_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_lit_f_post.gxp shaders/tex_lit_f_post.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_f_post.gxp shaders/tex_char_f_post.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/grade_post_lut_f.gxp shaders/grade_post_lut_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/grade_w1_f.gxp shaders/grade_w1_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/grade_w1_lut_f.gxp shaders/grade_w1_lut_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/grade_post_f.gxp shaders/grade_post_f.gxp
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/tex_char_f.gxp shaders/tex_char_f.gxp)
else()
  add_executable(amr_sphinx_compile src/host/amr_sphinx_compile.cpp)
  target_link_libraries(amr_sphinx_compile amr_core)
  add_executable(amr_inspect src/host/amr_inspect.cpp)
  target_link_libraries(amr_inspect amr_core)
  add_executable(amr_me_ui src/host/amr_me_ui.cpp src/host/ui_picture.cpp
                 src/host/ui_action_bench.cpp src/host/ui_widget_bench.cpp src/host/ui_tab_bench.cpp src/host/ui_rest_bench.cpp src/host/film_line_bench.cpp src/host/director_bench.cpp src/host/ui_list_bench.cpp
                 src/host/ui_field_bench.cpp src/host/ui_race_bench.cpp src/host/ui_draw_bench.cpp src/host/ui_game_bench.cpp
                 src/vita/me_ui_gxm.cpp)
  target_link_libraries(amr_me_ui PRIVATE amr_core)
  add_executable(ui_text_host EXCLUDE_FROM_ALL tools/ui_text_bench/host.cpp)
  target_link_libraries(ui_text_host PRIVATE amr_core)
  add_executable(ui_image_host EXCLUDE_FROM_ALL tools/ui_text_bench/image_host.cpp)
  target_link_libraries(ui_image_host PRIVATE amr_core)
  add_executable(amr_me_ui_data src/host/amr_me_ui_data.cpp)
  target_link_libraries(amr_me_ui_data PRIVATE amr_core)
  add_executable(me_smoke src/host/me_smoke.cpp)
  add_executable(me_boot tools/me_boot.cpp)
  target_link_libraries(me_boot PRIVATE amr_core)
  add_executable(me_cook_assets tools/me_cook_assets.cpp)
  target_link_libraries(me_cook_assets PRIVATE amr_core)
  add_executable(me_cook_audio tools/me_cook_audio.cpp)
  target_link_libraries(me_cook_audio PRIVATE amr_core)
  add_executable(me_cook_captions tools/me_cook_captions.cpp)
  target_link_libraries(me_cook_captions PRIVATE amr_core)
  add_executable(me_cook_loading_film tools/me_cook_loading_film.cpp)
  target_link_libraries(me_cook_loading_film PRIVATE amr_core)
  add_executable(me_cook_ui tools/me_cook_ui.cpp)
  target_link_libraries(me_cook_ui PRIVATE amr_core)
  add_executable(me_cook_particles tools/me_cook_particles.cpp third_party/meshoptimizer/simplifier.cpp third_party/meshoptimizer/allocator.cpp)
  target_link_libraries(me_cook_particles PRIVATE amr_core)
  add_executable(me_cook_menus tools/me_cook_menus.cpp)
  target_link_libraries(me_cook_menus PRIVATE amr_core)
  add_executable(me_cook_characters tools/me_cook_characters.cpp src/host/vsk_write.cpp src/vita/me_characters.cpp
    src/vita/camera.cpp src/vita/npc_cull.cpp)
  target_link_libraries(me_cook_characters PRIVATE amr_skin)
  add_executable(me_cook_scene tools/me_cook_scene.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp)
  target_link_libraries(me_cook_scene PRIVATE amr_core)
  add_executable(me_pack_textures tools/me_pack_textures.cpp src/vita/texture_pack.cpp src/vita/scene_file.cpp)
  target_link_libraries(me_pack_textures PRIVATE amr_core)
  add_executable(me_cook_collision tools/me_cook_collision.cpp)
  target_link_libraries(me_cook_collision PRIVATE amr_core)
  add_executable(me_sp01_audit tools/me_sp01_audit.cpp)
  target_link_libraries(me_sp01_audit PRIVATE amr_core)
  add_executable(me_menus_play tools/me_menus_play.cpp tools/me_settings_effects.cpp src/host/ui_picture.cpp src/vita/me_ui_gxm.cpp)
  target_link_libraries(me_menus_play PRIVATE amr_core)
  add_executable(me_sp01_play tools/me_sp01_play.cpp src/vita/scene_file.cpp)
  target_link_libraries(me_sp01_play PRIVATE amr_core)
  add_executable(me_world tools/me_world.cpp src/vita/scene_file.cpp src/vita/me_characters.cpp
    src/vita/camera.cpp src/vita/npc_cull.cpp)
  target_link_libraries(me_world PRIVATE amr_core amr_skin)
  add_executable(me_gaps tools/me_gaps.cpp)
  target_link_libraries(me_gaps PRIVATE amr_core amr_skin)
  add_executable(me_campaign_play tools/me_campaign_play.cpp)
  target_link_libraries(me_campaign_play PRIVATE amr_core)
  add_executable(me_course tools/me_course.cpp)
  target_link_libraries(me_course PRIVATE amr_core)
  add_executable(me_parkour_probe tools/me_parkour_probe.cpp)
  target_link_libraries(me_parkour_probe PRIVATE amr_core)
  add_executable(pc_oracle_host_trace tools/pc_oracle/host_trace.cpp)
  target_link_libraries(pc_oracle_host_trace PRIVATE amr_core)
  # The placed meshes and brushes of levels, and our sweeps against them, for tools/pc_function_bench/sweep.
  add_executable(pc_sweep_host tools/pc_function_bench/sweep/host_scene.cpp)
  target_link_libraries(pc_sweep_host PRIVATE amr_core)
  # Runs one of our functions on the inputs given to the same function of the PC game (tools/pc_function_bench).
  file(GLOB PC_FUNCTION_HOST CONFIGURE_DEPENDS tools/pc_function_bench/*.cpp)
  add_executable(pc_function_host ${PC_FUNCTION_HOST})
  target_link_libraries(pc_function_host PRIVATE amr_core)
  target_include_directories(pc_function_host PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  if(NOT APPLE)
    target_link_options(pc_function_host PRIVATE
    "LINKER:--wrap=_ZN3amr5World5eventEPNS_6ObjectEPKcPFvPNS_8FunctionEPhPKvES9_"
    "LINKER:--wrap=_ZN3amr5World11event_parmsEPNS_6ObjectEPKcRKSt8functionIFvPNS_8FunctionEPhEERKS5_IFvS7_PKhEEb")
  endif()
  find_path(ME_LZO_INCLUDE lzo/lzo1x.h)
  find_library(ME_LZO_LIBRARY lzo2)
  if(ME_LZO_INCLUDE AND ME_LZO_LIBRARY)
    target_link_libraries(amr_core PRIVATE ${ME_LZO_LIBRARY})
    target_include_directories(amr_core PRIVATE "${ME_LZO_INCLUDE}")
    set_property(SOURCE src/core/texture.cpp APPEND PROPERTY COMPILE_DEFINITIONS ME_TEXTURE_LZO)
    target_link_libraries(me_cook_ui PRIVATE ${ME_LZO_LIBRARY})
    target_include_directories(me_cook_ui PRIVATE "${ME_LZO_INCLUDE}")
    target_compile_definitions(me_cook_ui PRIVATE ME_TEXTURE_LZO)
  endif()
  target_link_libraries(me_smoke amr_core)
  add_executable(amr_post_grade src/host/amr_post_grade.cpp)
  target_link_libraries(amr_post_grade amr_core)
  add_executable(amr_natives src/host/amr_natives.cpp)
  target_link_libraries(amr_natives amr_core)
  add_executable(amr_nav src/host/amr_nav.cpp)
  target_link_libraries(amr_nav amr_core)
  add_executable(amr_world src/host/amr_world.cpp src/vita/npc_file.cpp
    src/vita/combat_visual.cpp src/vita/npc_cull.cpp src/vita/camera.cpp src/vita/w1_meeting.cpp)
  target_link_libraries(amr_world amr_skin)
  add_executable(amr_instances src/host/amr_instances.cpp)
  target_link_libraries(amr_instances amr_core)
  add_executable(amr_run src/host/amr_run.cpp)
  target_link_libraries(amr_run amr_core)
  add_executable(amr_config src/host/amr_config.cpp)
  target_link_libraries(amr_config amr_core)
  add_executable(amr_collision src/host/amr_collision.cpp)
  target_link_libraries(amr_collision amr_core)
  add_executable(me_strip_upk tools/me_strip_upk.cpp)
  target_link_libraries(me_strip_upk PRIVATE amr_core)
  add_executable(amr_body_cook src/host/amr_body_cook.cpp)
  target_link_libraries(amr_body_cook amr_core)
  add_executable(amr_textures src/host/amr_textures.cpp)
  target_link_libraries(amr_textures amr_core)
  # CookedPS3 texture caches use UE3 chunks of independent zlib streams.
  # uncompress2 reports the consumed input length as well as output size.
  find_package(ZLIB 1.2.9 QUIET)
  if(ZLIB_FOUND)
    target_link_libraries(amr_core PRIVATE ZLIB::ZLIB)
    set_property(SOURCE src/core/texture.cpp tests/unit/test_texture.cpp
                 APPEND PROPERTY COMPILE_DEFINITIONS AMR_TEXTURE_PS3_ZLIB)
  endif()
  add_executable(amr_meshes src/host/amr_meshes.cpp src/vita/alice_file.cpp)
  target_sources(amr_meshes PRIVATE src/vita/scene_file.cpp src/vita/scene_batch.cpp)
  target_sources(amr_meshes PRIVATE src/vita/npc_light.cpp)
  target_sources(amr_meshes PRIVATE src/host/irradiance_bake.cpp)
  target_link_libraries(amr_meshes amr_core)
  add_executable(amr_stream_unload_probe tools/stream_unload_probe.cpp)
  target_link_libraries(amr_stream_unload_probe amr_core)
  add_executable(amr_streamwalk tools/streamwalk.cpp)
  target_link_libraries(amr_streamwalk amr_core)
  add_executable(amr_import_audit tools/import_audit.cpp)
  target_link_libraries(amr_import_audit amr_core)
  add_executable(amr_skel src/host/amr_skel.cpp src/host/vsk_write.cpp)
  target_link_libraries(amr_skel amr_core)
  add_executable(amr_npc src/host/amr_npc.cpp src/host/vsk_write.cpp)
  target_link_libraries(amr_npc amr_core)
  add_executable(amr_audio src/host/amr_audio.cpp)
  target_link_libraries(amr_audio amr_core)
  add_executable(amr_ui src/host/amr_ui.cpp)
  target_link_libraries(amr_ui amr_core)
  add_executable(amr_ui_source src/host/amr_ui_source.cpp)
  target_link_libraries(amr_ui_source amr_core)
  add_executable(amr_alice_assets src/vita/alice_assets.cpp src/vita/alice_file.cpp)
  target_link_libraries(amr_alice_assets amr_core)
  add_executable(amr_vtex_chain tools/vtex_chain_audit.cpp)
  target_link_libraries(amr_vtex_chain amr_core)
  add_executable(amr_game_probe src/vita/game_camera_probe.cpp src/vita/camera.cpp)
  target_link_libraries(amr_game_probe amr_core)

  find_package(Threads REQUIRED)
  enable_testing()
  add_executable(sp00_celeste_test tests/sp00_celeste.cpp src/vita/sp00_celeste_fallback.cpp)
  target_link_libraries(sp00_celeste_test PRIVATE amr_skin)
  foreach(scenario primary secondary local missing invalid packed)
    add_test(NAME sp00_celeste_${scenario} COMMAND sp00_celeste_test ${scenario})
  endforeach()
  add_test(NAME script_determinism_required_data
    COMMAND "${CMAKE_COMMAND}" "-DAMR_RUN=$<TARGET_FILE:amr_run>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/script_determinism.cmake")
  set_tests_properties(script_determinism_required_data PROPERTIES LABELS "private-data")
  if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(amr_tick_cost_probe tools/tick_cost_probe.cpp)
    target_link_libraries(amr_tick_cost_probe amr_core ${CMAKE_DL_LIBS})
  endif()
  add_executable(amr_skin_proof tools/skin_proof.cpp)
  add_executable(amr_cin121b_check EXCLUDE_FROM_ALL tests/tool/check_cin121b.cpp)
  target_link_libraries(amr_cin121b_check PRIVATE amr_skin)
  target_sources(amr_skin_proof PRIVATE src/vita/npc_file.cpp src/vita/npc_cull.cpp
    src/vita/npc_light.cpp)
  target_link_libraries(amr_skin_proof amr_skin)
  add_test(NAME skin_required_data COMMAND amr_skin_proof)
  set_tests_properties(skin_required_data PROPERTIES LABELS "private-data")
  add_executable(amr_skin_cost tools/skin_cost.cpp)
  target_sources(amr_skin_cost PRIVATE src/vita/npc_file.cpp src/vita/npc_light.cpp)
  target_link_libraries(amr_skin_cost amr_skin)
  add_executable(ui_data_tests EXCLUDE_FROM_ALL tests/unit/test_main.cpp tests/unit/test_ui_data.cpp
    tests/unit/test_config.cpp tests/unit/test_natives_core.cpp tests/unit/test_ui_draw_batches.cpp
    tests/unit/test_me_ui_gxm.cpp src/vita/me_ui_gxm.cpp)
  target_link_libraries(ui_data_tests PRIVATE amr_core)
  add_executable(amr_unit_tests tests/unit/test_main.cpp tests/unit/test_name_block.cpp tests/unit/test_bsp_check.cpp tests/unit/test_hull_check.cpp tests/unit/test_cylinder_check.cpp tests/unit/test_find_spot.cpp tests/unit/test_particle_read.cpp tests/unit/test_octree_order.cpp tests/unit/test_lock_retry.cpp tests/unit/test_package.cpp
    tests/unit/test_upk_stripper.cpp
    tests/unit/test_mepak_vfs.cpp
    tests/unit/test_props.cpp tests/unit/test_vm.cpp tests/unit/test_natives_core.cpp
    tests/unit/test_world_data.cpp tests/unit/test_config.cpp tests/unit/test_ui_data.cpp tests/unit/test_me_language.cpp
    tests/unit/test_ui_draw_batches.cpp tests/unit/test_save_sign.cpp tests/unit/test_game.cpp
    tests/unit/test_player.cpp tests/unit/test_kismet.cpp tests/unit/test_scenario.cpp
    tests/unit/test_checkpoint.cpp
    tests/unit/test_detmath.cpp
    tests/unit/test_streaming.cpp tests/unit/test_navigation.cpp
    tests/unit/test_w1_streaming_policy.cpp
    tests/unit/test_level_stream_gate.cpp
    tests/unit/test_matinee.cpp
    tests/unit/test_texture.cpp tests/unit/test_collision.cpp tests/unit/test_mesh.cpp
    tests/unit/test_decode_ahead.cpp
    tests/unit/test_anim.cpp tests/unit/test_animtree.cpp tests/unit/test_pose_plan.cpp tests/unit/test_me_pose_pc.cpp tests/unit/test_me_face.cpp
    tests/unit/test_actor_collision.cpp
    tests/unit/test_gxm_swizzle.cpp
    tests/unit/test_audio.cpp
    tests/unit/test_me_audio.cpp tests/unit/test_me_sound_loops.cpp
    tests/unit/test_me_body.cpp
    tests/unit/test_me_inherited_structs.cpp
    tests/unit/test_me_captions.cpp
    tests/unit/test_audio_runtime.cpp
    tests/unit/test_audio_echo.cpp
    tests/unit/test_audio_prefetch.cpp
    tests/unit/test_audio_stream.cpp
    tests/unit/test_audio_ring.cpp
    tests/unit/test_gfx.cpp
    tests/unit/test_w1_natives.cpp tests/unit/test_w1_fight.cpp tests/unit/test_alice_outfit.cpp
    tests/unit/test_kismet_ops.cpp
    tests/unit/test_enemy_natives.cpp
    tests/unit/test_tv0002_particle_setactive.cpp
    tests/unit/test_particle_residency.cpp
    tests/unit/test_particle_life.cpp
    tests/unit/test_unload_keys.cpp
    tests/unit/test_particle_visual.cpp tests/unit/test_particle_tape.cpp tests/unit/test_particle_look.cpp
    tests/unit/test_npc_manifest.cpp tests/unit/test_npc_skin.cpp
    tests/unit/test_vita_printf.cpp
    tests/unit/test_shader_stage.cpp
    src/vita/npc_file.cpp src/vita/npc_cull.cpp src/vita/combat_visual.cpp
    src/vita/w1_meeting.cpp tests/unit/test_w1_meeting.cpp
    tests/unit/test_post_grade.cpp
    tests/unit/test_npc_light.cpp src/vita/npc_light.cpp
    tests/unit/test_contact_shadow.cpp
    tests/unit/test_follow_camera.cpp src/vita/camera.cpp
    tests/unit/test_skin_normals.cpp
    tests/unit/test_me_sim_perf.cpp tests/unit/test_me_controls_30fps.cpp)
  target_link_libraries(amr_unit_tests amr_core Threads::Threads)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_parkour.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_phase1_parity.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_shimmy.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_barge.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_balance.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_ledgewalk.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_ladder.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_pain.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_swing.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_sp01.cpp tests/unit/test_me_sp01_kismet_ai.cpp
    tests/unit/test_me_campaign.cpp)
  target_link_libraries(amr_unit_tests amr_skin)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_skin_neon.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_skin_perf.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_level_file.cpp src/host/vsk_write.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_mesh_level.cpp tests/unit/test_body_shadow.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_scene_qualification.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_scene_material.cpp)
  add_test(NAME scene_material_classification COMMAND amr_unit_tests scene_material_opacity_only_rgb)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_tick_pmu.cpp tests/unit/test_phase_pmu.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_frame_pipeline.cpp tests/unit/test_frame_probe.cpp tests/unit/test_gpu_scenes.cpp tests/unit/test_pre_pool.cpp tests/unit/test_gpu_pipeline.cpp tests/unit/test_menu_pictures.cpp tests/unit/test_skin_ring_layout.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_live_pad.cpp tests/unit/test_route.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_reference_stores.cpp)
  # The absolute path of the checkout goes only to the files that read it. Given to the whole program, it
  # makes ccache run the preprocessor on each test file before it finds the object of another checkout.
  set_property(SOURCE tests/unit/test_checkpoint.cpp tests/unit/test_shader_stage.cpp tests/unit/test_heap_log.cpp tests/unit/test_level_resident.cpp tests/unit/test_live_pad.cpp
    tests/unit/test_matinee.cpp tests/unit/test_me_pc_oracle.cpp tests/unit/test_me_sp01_kismet_ai.cpp tests/unit/test_reference_stores.cpp
    tests/unit/test_route.cpp tests/unit/test_scenario.cpp tests/unit/test_thread_layout.cpp
    tests/unit/test_detmath.cpp tests/unit/test_vita_printf.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS AMR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  set_property(SOURCE tests/unit/test_reference_stores.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS AMR_BUILD_DIR="${CMAKE_BINARY_DIR}")
  target_sources(amr_unit_tests PRIVATE tests/unit/test_collision_cook.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_body_blob.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_cast_clip.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_morph_natives.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_tv0050_death.cpp)
  if(AMR_DET_BASELINE)
    target_compile_definitions(amr_unit_tests PRIVATE AMR_DETMATH_STDLIB)
  endif()
  target_sources(amr_unit_tests PRIVATE tests/unit/test_sphinx.cpp)
  add_executable(amr_w2_fixture tests/unit/w2_fixture.cpp
    tests/unit/w2_hysteria_vectors.cpp tests/unit/w2_bootstrap_vectors.cpp tests/unit/w2_cp_fixture.cpp)
  target_link_libraries(amr_w2_fixture amr_core)
  foreach(lane IN ITEMS boot hub rr1 rr2)
    foreach(mode IN ITEMS retained nrm1)
      add_test(NAME w2_${lane}_${mode} COMMAND amr_w2_fixture ${lane} ${mode})
      set_tests_properties(w2_${lane}_${mode} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
    endforeach()
  endforeach()
  add_executable(amr_ch2_docks_fixture tests/unit/ch2_docks_fixture.cpp)
  target_link_libraries(amr_ch2_docks_fixture amr_core)
  add_executable(amr_ch2_tundra_fixture tests/unit/ch2_tundra_fixture.cpp)
  target_link_libraries(amr_ch2_tundra_fixture amr_core)
  add_executable(amr_ch2_depths_fixture tests/unit/ch2_depths_fixture.cpp)
  target_link_libraries(amr_ch2_depths_fixture amr_core)
  add_executable(amr_ch2_w3_fixture tests/unit/ch2_w3_fixture.cpp)
  target_link_libraries(amr_ch2_w3_fixture amr_core)
  add_executable(amr_ch3_ride_fixture tests/unit/ch3_ride_fixture.cpp)
  target_link_libraries(amr_ch3_ride_fixture amr_core)
  add_executable(amr_w2_final_fixture tests/unit/w2_final_fixture.cpp)
  target_link_libraries(amr_w2_final_fixture amr_core)

  add_executable(amr_w1_health_tests tests/unit/test_main.cpp tests/unit/test_w1_health.cpp)
  target_link_libraries(amr_w1_health_tests amr_core)
  add_test(NAME w1_health_death_unit COMMAND amr_w1_health_tests)
  set_tests_properties(w1_health_death_unit PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
  add_executable(amr_sphinx_fixture tests/unit/sphinx_fixture_driver.cpp tests/unit/sphinx_boundary_fixtures.cpp)
  target_link_libraries(amr_sphinx_fixture amr_core)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    if(UNIX)
      add_test(NAME vita_updater COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/tool/test_vita_updater.py" --no-skip)
    endif()
    add_test(NAME cooked_revision COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/tool/test_cooked_revision.py")
    add_test(NAME vita_file_modes COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/tool/test_vita_file_modes.py")
    add_test(NAME vita_shader_stages COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_shader_stages.py")
    add_test(NAME vita_water_transfer COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/tool/test_water_transfer.py")
  endif()
  # The oracle is a Python host tool and has no engine or packaging inputs.
  add_executable(amr_ui_replay src/host/amr_ui_replay.cpp)
  target_link_libraries(amr_ui_replay amr_core)

  set(AMR_UI_ORACLE_PAYLOADS "" CACHE PATH "Directory of owner's extracted GFx RawData files")
  set(AMR_UI_ORACLE_EXCHANGE "" CACHE PATH "Lab exchange directory for TV-0028")
  set(AMR_W2_CP_VECTORS "" CACHE FILEPATH "Owner's TV-0030-w2-cp-gates.json")
  set(AMR_W2_CP_COVERAGE "" CACHE FILEPATH "Owner's CP_World coverage manifest")
  set(AMR_W2_HYSTERIA_VECTORS "" CACHE FILEPATH "Owner's TV-0030-hysteria.json")
  set(AMR_W2_HYSTERIA_ARCHETYPE_VECTORS "" CACHE FILEPATH "Owner's TV-0030-hysteria-archetype.json")
  set(AMR_W2_BOOTSTRAP_VECTORS "" CACHE FILEPATH "Owner's TV-0055.json")
  set(AMR_W2_MECHANICS_VECTORS "" CACHE FILEPATH "Owner's TV-0057.json")
  set(AMR_W2_FINAL_VECTORS "" CACHE FILEPATH "Owner's TV-0061.json")
  set(AMR_W2_FINAL_FACTORIES "" CACHE FILEPATH "Owner's w2-final-wings-factories.json")
  set(AMR_CH2_TUNDRA_VECTORS "" CACHE FILEPATH "Owner's Chapter 2 Tundra vectors")
  set(AMR_CH2_TUNDRA_EVIDENCE "" CACHE FILEPATH "Owner's Chapter 2 Tundra evidence manifest")
  set(AMR_CH2_W1_COMPLETION_VECTORS "" CACHE FILEPATH "Owner's Chapter 2 W1 completion vectors")
  if(Python3_Interpreter_FOUND AND AMR_CH2_TUNDRA_VECTORS AND AMR_CH2_TUNDRA_EVIDENCE)
    foreach(lane vectors route handoff)
      add_test(NAME ch2_tundra_${lane} COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_ch2_tundra.py"
        $<TARGET_FILE:amr_ch2_tundra_fixture> "${lane}"
        "${AMR_CH2_TUNDRA_VECTORS}" "${AMR_CH2_TUNDRA_EVIDENCE}")
      set_tests_properties(ch2_tundra_${lane} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
    endforeach()
  endif()

  if(Python3_Interpreter_FOUND AND AMR_CH2_W1_COMPLETION_VECTORS)
    add_test(NAME ch2_w1_completion COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_ch2_w1_completion.py"
      $<TARGET_FILE:amr_ch2_tundra_fixture> "${AMR_CH2_W1_COMPLETION_VECTORS}")
    set_tests_properties(ch2_w1_completion PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
  endif()

  set(AMR_CH2_DEPTHS_S1 "" CACHE FILEPATH "Owner's Chapter 2 W2 Crash/Town vectors")
  set(AMR_CH2_DEPTHS_S2 "" CACHE FILEPATH "Owner's Chapter 2 W2 Theatre/exit vectors")
  if(Python3_Interpreter_FOUND AND Python3_VERSION VERSION_GREATER_EQUAL 3.10 AND
      AMR_CH2_DEPTHS_S1 AND AMR_CH2_DEPTHS_S2)
    foreach(lane vectors route)
      add_test(NAME ch2_depths_${lane} COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_ch2_depths.py"
        $<TARGET_FILE:amr_ch2_depths_fixture> "${lane}" "${AMR_CH2_DEPTHS_S1}" "${AMR_CH2_DEPTHS_S2}")
      set_tests_properties(ch2_depths_${lane} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
    endforeach()
  endif()

  set(AMR_CH2_W3_VECTORS "" CACHE FILEPATH "Owner's Chapter 2 W3 Coral-to-Ride vectors")
  if(Python3_Interpreter_FOUND AND AMR_CH2_W3_VECTORS)
    add_test(NAME ch2_w3_coral_to_ride COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_ch2_w3.py"
      $<TARGET_FILE:amr_ch2_w3_fixture> "${AMR_CH2_W3_VECTORS}")
    set_tests_properties(ch2_w3_coral_to_ride PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
  endif()
  set(AMR_CH2_DOCKS_VECTORS "" CACHE FILEPATH "Owner's Chapter 2 London Docks vectors")
  if(Python3_Interpreter_FOUND AND Python3_VERSION VERSION_GREATER_EQUAL 3.9)
    if(AMR_CH2_DOCKS_VECTORS)
      add_test(NAME ch2_docks_handoff COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w2_final.py"
        $<TARGET_FILE:amr_w2_final_fixture> handoff)
      set_tests_properties(ch2_docks_handoff PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      foreach(lane IN ITEMS vectors route)
        add_test(NAME ch2_docks_${lane} COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_ch2_docks.py"
          $<TARGET_FILE:amr_ch2_docks_fixture> "${lane}" "${AMR_CH2_DOCKS_VECTORS}")
        set_tests_properties(ch2_docks_${lane} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      endforeach()
    endif()
    if(AMR_W2_FINAL_VECTORS AND AMR_W2_FINAL_FACTORIES)
      add_test(NAME w2final_tv0061 COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_tv0061.py"
        $<TARGET_FILE:amr_w2_final_fixture> "${AMR_W2_FINAL_VECTORS}" "${AMR_W2_FINAL_FACTORIES}")
      set_tests_properties(w2final_tv0061 PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
    endif()
    foreach(lane IN ITEMS aim assembly smeltery finished skipped stop invalid)
      add_test(NAME w2final_${lane} COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w2_final.py"
        $<TARGET_FILE:amr_w2_final_fixture> ${lane})
      set_tests_properties(w2final_${lane} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
    endforeach()
    if(AMR_W2_MECHANICS_VECTORS)
      add_executable(amr_w2_native_vectors tests/unit/w2_native_vectors.cpp)
      target_link_libraries(amr_w2_native_vectors amr_core)
      add_test(NAME w2_tv0057_native_contract COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w2_native_vectors.py"
        $<TARGET_FILE:amr_w2_native_vectors> "${AMR_W2_MECHANICS_VECTORS}")
      foreach(mode IN ITEMS retained nrm1)
        add_test(NAME w2_tv0057_cooked_contract_${mode} COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w2_mechanics_script_vectors.py"
          $<TARGET_FILE:amr_w2_fixture> "${AMR_W2_MECHANICS_VECTORS}" ${mode})
        set_tests_properties(w2_tv0057_cooked_contract_${mode} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
        add_test(NAME w2_mechanics_${mode} COMMAND amr_w2_fixture mechanics ${mode})
        set_tests_properties(w2_mechanics_${mode} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      endforeach()
    endif()
    if(AMR_W2_BOOTSTRAP_VECTORS)
      foreach(mode IN ITEMS retained nrm1)
        add_test(NAME w2_tv0055_bootstrap_${mode} COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w2_bootstrap_vectors.py"
          $<TARGET_FILE:amr_w2_fixture> "${AMR_W2_BOOTSTRAP_VECTORS}" ${mode})
        set_tests_properties(w2_tv0055_bootstrap_${mode} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      endforeach()
    endif()
    if(AMR_W2_HYSTERIA_VECTORS)
      add_test(NAME w2_tv0030_hysteria COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w2_hysteria_vectors.py"
        $<TARGET_FILE:amr_w2_fixture> "${AMR_W2_HYSTERIA_VECTORS}")
      set_tests_properties(w2_tv0030_hysteria PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
    endif()
    if(AMR_W2_HYSTERIA_ARCHETYPE_VECTORS)
      add_test(NAME w2_tv0030_hysteria_archetype COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w2_hysteria_vectors.py"
        $<TARGET_FILE:amr_w2_fixture> "${AMR_W2_HYSTERIA_ARCHETYPE_VECTORS}")
      set_tests_properties(w2_tv0030_hysteria_archetype PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
    endif()
    if(AMR_W2_CP_VECTORS AND AMR_W2_CP_COVERAGE)
      set(cp_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w2_cp_gates.py")
      foreach(mode IN ITEMS retained nrm1)
        add_test(NAME w2_tv0030_cp_gates_${mode} COMMAND "${Python3_EXECUTABLE}" -B
          "${cp_test}" $<TARGET_FILE:amr_w2_fixture> "${AMR_W2_CP_VECTORS}" "${AMR_W2_CP_COVERAGE}" ${mode})
        set_tests_properties(w2_tv0030_cp_gates_${mode} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      endforeach()
      add_test(NAME w2_cp_encounter_parity COMMAND "${Python3_EXECUTABLE}" -B
        "${cp_test}" $<TARGET_FILE:amr_w2_fixture> parity)
      set_tests_properties(w2_cp_encounter_parity PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
    endif()
    set(ui_oracle_dir "${CMAKE_CURRENT_SOURCE_DIR}/tools/ui_oracle")
    add_custom_target(amr_ui_oracle
      COMMAND "${Python3_EXECUTABLE}" -B "${ui_oracle_dir}/oracle.py" --help
      VERBATIM)
    add_test(NAME ui_oracle_unit
      COMMAND "${Python3_EXECUTABLE}" -B "${ui_oracle_dir}/test_oracle.py")
    add_test(NAME qualification_receipts
      COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/qualification/test_summarize.py")
    add_test(NAME qualification_mock_session
      COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/qualification/test_session.py")
    if(AMR_UI_ORACLE_PAYLOADS AND AMR_UI_ORACLE_EXCHANGE)
      add_test(NAME ui_native_tv0028 COMMAND "${Python3_EXECUTABLE}" -B
        "${ui_oracle_dir}/test_native.py" $<TARGET_FILE:amr_ui_replay>
        "${AMR_UI_ORACLE_PAYLOADS}" "${AMR_UI_ORACLE_EXCHANGE}")
      add_test(NAME ui_oracle_tv0028 COMMAND "${Python3_EXECUTABLE}" -B
        "${ui_oracle_dir}/test_tv0028.py" "${AMR_UI_ORACLE_PAYLOADS}" "${AMR_UI_ORACLE_EXCHANGE}")
      set_tests_properties(ui_oracle_tv0028 PROPERTIES LABELS "private-data")
    endif()
  endif()
  if(Python3_Interpreter_FOUND)
    add_test(NAME sphinx_tv0009 COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_tv0009.py" $<TARGET_FILE:amr_sphinx_fixture>)
    add_test(NAME sphinx_tv0009_fight_runtime COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_tv0009_fight_runtime.py" $<TARGET_FILE:amr_sphinx_fixture>)
    foreach(spec IN ITEMS 0013 0014)
      add_test(NAME sphinx_tv${spec} COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_sphinx_boundaries.py" $<TARGET_FILE:amr_sphinx_fixture> TV-${spec})
    endforeach()
    add_test(NAME sphinx_tv0025_wave2 COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_tv0025_wave2.py" $<TARGET_FILE:amr_sphinx_fixture>)
    add_test(NAME sphinx_tv0026_strikeback COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_tv0026_sphinx.py" $<TARGET_FILE:amr_sphinx_fixture>)
    add_test(NAME sphinx_tv0027 COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_tv0027.py" $<TARGET_FILE:amr_sphinx_fixture>)
    set_tests_properties(sphinx_tv0009 sphinx_tv0009_fight_runtime sphinx_tv0013 sphinx_tv0014 sphinx_tv0025_wave2
      sphinx_tv0026_strikeback sphinx_tv0027 PROPERTIES LABELS "private-data")
    if(TARGET amr_world)
      add_executable(amr_w1_family_fixture tests/unit/w1_family_fixture.cpp)
      target_link_libraries(amr_w1_family_fixture amr_core)
      foreach(family IN ITEMS doomgrub madcap eyepot eyepot-direct eyepot-area madcap-loss)
        add_test(NAME w1_family_${family} COMMAND amr_w1_family_fixture ${family} --verify-prefix)
        set_tests_properties(w1_family_${family} PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      endforeach()
      add_test(NAME w1_tv0028_gfx COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_tv0028.py" $<TARGET_FILE:amr_world>)
      set_tests_properties(w1_tv0028_gfx PROPERTIES LABELS "private-data")
      add_test(NAME w1_checkpoint_replay COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w1_checkpoint_replay.py"
        $<TARGET_FILE:amr_world> $<TARGET_FILE:amr_unit_tests>)
      set_tests_properties(w1_checkpoint_replay PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      add_executable(amr_w1_death_reload_fixture tests/unit/w1_death_reload_fixture.cpp)
      target_link_libraries(amr_w1_death_reload_fixture amr_core)
      target_compile_definitions(amr_w1_death_reload_fixture PRIVATE
        AMR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
      add_test(NAME w1_death_reload_retained COMMAND amr_w1_death_reload_fixture)
      add_test(NAME w1_death_reload_nrm1 COMMAND amr_w1_death_reload_fixture --release-packages)
      set_tests_properties(w1_death_reload_retained w1_death_reload_nrm1
        PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      add_test(NAME w1_fight_package_release COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w1_package_release.py" $<TARGET_FILE:amr_world>)
      set_tests_properties(w1_fight_package_release PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      set(AMR_W1_FIGHT_REFERENCE_WORLD "" CACHE FILEPATH
        "Diagnostics-enabled amr_world for the optional portable W1 parity gate")
      if(NOT AMR_FIGHT_DIAGNOSTICS AND AMR_W1_FIGHT_REFERENCE_WORLD)
        add_test(NAME w1_fight_portable_parity COMMAND "${Python3_EXECUTABLE}"
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/test_w1_package_release.py"
          $<TARGET_FILE:amr_world> "${AMR_W1_FIGHT_REFERENCE_WORLD}")
        set_tests_properties(w1_fight_portable_parity PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
      endif()
    endif()
  endif()
  add_executable(test_me_captions tests/unit/test_main.cpp tests/unit/test_me_captions.cpp)
  target_link_libraries(test_me_captions PRIVATE amr_core amr_skin Threads::Threads)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_dependencies(test_me_captions me_cook_audio)
    target_compile_definitions(test_me_captions PRIVATE ME_COUNT_MIX_ALLOCATIONS
      ME_TEST_COOK_AUDIO="$<TARGET_FILE:me_cook_audio>")
    target_link_options(test_me_captions PRIVATE -Wl,--wrap=_Znwm -Wl,--wrap=_Znam)
  endif()
  add_test(NAME me_captions COMMAND test_me_captions)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_transfer.cpp)
  add_test(NAME test_me_transfer COMMAND amr_unit_tests me_transfer_)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_reflections.cpp)
  add_test(NAME test_me_mirror COMMAND amr_unit_tests me_mirror_)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_flare.cpp)
  add_test(NAME test_me_flare COMMAND amr_unit_tests me_flare_)
  add_executable(me_auto_player tools/me_auto_player.cpp tools/me_tutorial_run.cpp src/host/ui_picture.cpp src/vita/me_ui_gxm.cpp tools/me_route_limit.cpp tools/me_route_cost.cpp tools/me_cache_model.cpp tools/me_route_work.cpp src/vita/me_audio_bridge.cpp
    src/vita/level_pack.cpp src/vita/level_resident.cpp src/vita/scene_lod_stream.cpp
    src/vita/me_sp01_vita.cpp src/vita/me_characters.cpp src/vita/scene_file.cpp
    src/vita/camera.cpp src/vita/npc_cull.cpp)
  target_link_libraries(me_auto_player PRIVATE amr_core amr_skin Threads::Threads)
  target_include_directories(me_auto_player PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  set(ME_PAD_RUNTIME src/vita/me_audio_bridge.cpp
    src/vita/level_pack.cpp src/vita/level_resident.cpp src/vita/scene_lod_stream.cpp
    src/vita/me_sp01_vita.cpp src/vita/me_characters.cpp src/vita/scene_file.cpp
    src/vita/camera.cpp src/vita/npc_cull.cpp)
  add_executable(me_pad_bench EXCLUDE_FROM_ALL tools/me_pad_bench.cpp ${ME_PAD_RUNTIME})
  add_executable(me_frame_allocations tests/frame_allocations.cpp ${ME_PAD_RUNTIME})
  target_link_libraries(me_frame_allocations PRIVATE amr_core amr_skin Threads::Threads)
  add_test(NAME me_frame_allocations COMMAND me_frame_allocations)
  target_link_libraries(me_pad_bench PRIVATE amr_core amr_skin Threads::Threads)
  add_executable(skin_kernel_proof EXCLUDE_FROM_ALL tools/skin_kernel_proof.cpp)
  target_link_libraries(skin_kernel_proof PRIVATE amr_core amr_skin)
  add_executable(me_level_pictures EXCLUDE_FROM_ALL tools/me_level_pictures.cpp src/vita/camera.cpp)
  target_link_libraries(me_level_pictures PRIVATE amr_core amr_skin)

  # Includes the host port stub and the production SP01 adapter used by
  # the bank tests. Keep focused sanitizer builds independent of the suite.
  add_executable(test_me_audio EXCLUDE_FROM_ALL tests/unit/test_main.cpp tests/unit/test_me_audio.cpp tests/unit/test_me_sound_loops.cpp
    tests/unit/test_me_vita_glue.cpp src/vita/me_hud_gxm.cpp src/vita/me_audio_bridge.cpp
    src/vita/me_sp01_vita.cpp src/vita/me_characters.cpp src/vita/scene_file.cpp
    src/vita/camera.cpp src/vita/npc_cull.cpp)
  target_link_libraries(test_me_audio PRIVATE amr_core amr_skin Threads::Threads)
  add_test(NAME me_audio COMMAND amr_unit_tests me_audio_)
  add_executable(test_me_ladder tests/unit/test_main.cpp tests/unit/test_me_ladder.cpp)
  target_link_libraries(test_me_ladder PRIVATE amr_core amr_skin Threads::Threads)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_compile_definitions(test_me_ladder PRIVATE ME_COUNT_CONTACT_ALLOCATIONS)
    target_link_options(test_me_ladder PRIVATE -Wl,--wrap=_Znwm -Wl,--wrap=_Znam)
  endif()
  add_test(NAME me_ladder COMMAND test_me_ladder)
  add_test(NAME unit COMMAND amr_unit_tests)
  # Real APT1 images and packages: set AMR_PARTICLE_DATA_DIR, AMR_PARTICLE_IMAGE_DIR
  # and AMR_PARTICLE_MANIFEST; the case prints SKIP without them.
  add_test(NAME particle_life_required_data COMMAND amr_unit_tests particle_life_retail_templates)
  set_tests_properties(particle_life_required_data PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
  # Keep full-world fixtures in separate processes: subsystem native owners
  # currently retain state beyond an individual scenario's lifetime.
  add_executable(amr_player_context_tests tests/unit/test_main.cpp
    tests/unit/test_player_context_data.cpp)
  target_include_directories(amr_player_context_tests PRIVATE tests/unit)
  target_link_libraries(amr_player_context_tests amr_core)
  add_test(NAME player_context_required_data COMMAND amr_player_context_tests)
  set_tests_properties(player_context_required_data PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)

  add_executable(amr_player_replay_tests tests/unit/test_main.cpp
    tests/unit/test_player_replay_data.cpp)
  target_include_directories(amr_player_replay_tests PRIVATE tests/unit)
  target_link_libraries(amr_player_replay_tests amr_core)
  target_sources(amr_player_replay_tests PRIVATE tests/unit/test_live_pad_data.cpp)
  add_test(NAME player_replay_required_data COMMAND amr_player_replay_tests)
  set_tests_properties(player_replay_required_data PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)

  # Property-based fuzz of pawn movement (docs/MOVEMENT.md). Synthetic scenes only.
  add_executable(amr_movement_fuzz tests/unit/test_main.cpp tests/unit/test_movement_fuzz.cpp)
  target_include_directories(amr_movement_fuzz PRIVATE tests/unit)
  target_link_libraries(amr_movement_fuzz amr_core)
  add_test(NAME movement_fuzz COMMAND amr_movement_fuzz)

  add_executable(amr_scene_binding_tests tests/unit/test_main.cpp
    tests/unit/test_scene_binding.cpp src/vita/scene_file.cpp)
  target_include_directories(amr_scene_binding_tests PRIVATE tests/unit)
  target_link_libraries(amr_scene_binding_tests amr_core)
  add_test(NAME scene_binding_required_data COMMAND amr_scene_binding_tests)
  set_tests_properties(scene_binding_required_data PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
  add_executable(amr_scene_lightmap_tests tests/unit/test_main.cpp tests/unit/test_scene_lightmap_conversion.cpp src/vita/scene_file.cpp src/vita/alice_file.cpp src/vita/npc_light.cpp)
  target_include_directories(amr_scene_lightmap_tests PRIVATE tests/unit)
  target_sources(amr_scene_lightmap_tests PRIVATE src/vita/scene_batch.cpp)
  target_sources(amr_scene_lightmap_tests PRIVATE src/host/irradiance_bake.cpp)
  target_link_libraries(amr_scene_lightmap_tests amr_core)
  add_test(NAME scene_lightmap_conversion COMMAND amr_scene_lightmap_tests)
  set_tests_properties(scene_lightmap_conversion PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
  add_executable(amr_scene_diagnose tools/scene_diagnose.cpp src/vita/scene_file.cpp)
  target_link_libraries(amr_scene_diagnose amr_core)
  add_executable(amr_scene_qualify tools/scene_qualify.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp src/vita/camera.cpp)
  target_link_libraries(amr_scene_qualify amr_core)
  add_executable(amr_scene_draw_audit tools/scene_draw_audit.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp)
  target_link_libraries(amr_scene_draw_audit amr_core)
  add_executable(amr_scene_pixel_probe tools/scene_pixel_probe.cpp src/vita/scene_file.cpp)
  target_sources(amr_scene_pixel_probe PRIVATE src/vita/scene_batch.cpp)
  target_link_libraries(amr_scene_pixel_probe amr_core)
  add_executable(amr_pose_replay tools/pose_replay.cpp src/vita/camera.cpp)
  add_executable(amr_particle_visual_probe tools/particle_visual_probe.cpp)
  target_link_libraries(amr_particle_visual_probe amr_skin)
  add_executable(amr_skin_bench tools/skin_bench.cpp)
  target_link_libraries(amr_skin_bench amr_skin)
  add_executable(amr_skin_capture_compare tools/skin_capture_compare.cpp)
  # alice_file.h includes core/skelmesh.h; inherit the core FP policy too.
  target_link_libraries(amr_skin_capture_compare PRIVATE amr_core)
  target_link_libraries(amr_pose_replay amr_core)
  add_executable(amr_npc_cull_replay tools/npc_cull_replay.cpp src/vita/camera.cpp
    src/vita/npc_file.cpp src/vita/npc_cull.cpp)
  target_link_libraries(amr_npc_cull_replay amr_skin)
  add_executable(amr_bsp_surface_probe tools/bsp_surface_probe.cpp)
  target_link_libraries(amr_bsp_surface_probe amr_core)
  # CW: read-only face material/mesh probe and the production-path head renderer.
  add_executable(amr_cw_probe tools/cw_face_probe.cpp)
  target_link_libraries(amr_cw_probe amr_core)
  add_executable(amr_cw_face_render tools/cw_face_render.cpp src/vita/camera.cpp
    src/vita/npc_light.cpp src/vita/alice_file.cpp)
  target_link_libraries(amr_cw_face_render amr_core)
  add_executable(amr_audio_level_tests tests/unit/test_main.cpp tests/unit/test_audio_level_data.cpp)
  target_include_directories(amr_audio_level_tests PRIVATE tests/unit)
  target_link_libraries(amr_audio_level_tests amr_core)
  add_test(NAME audio_level_required_data COMMAND amr_audio_level_tests)
  set_tests_properties(audio_level_required_data PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)

endif()

# DA: opt-in host proof executes the production interactive loop with a command sink.
option(AMR_PIPELINE_PROOF "Build the host pipeline game-loop proof" OFF)
if(AMR_PIPELINE_PROOF AND NOT AMR_VITA)
  add_subdirectory(tests/pipeline)
endif()

# Host-only material-class/coverage and HSR image-parity proof.
if(NOT AMR_VITA)
  add_executable(amr_hsr_census tools/hsr_census.cpp src/vita/alice_file.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp src/vita/npc_light.cpp src/vita/camera.cpp src/host/irradiance_bake.cpp)
  target_link_libraries(amr_hsr_census amr_core)
  add_executable(amr_post_lut_proof tools/post_lut_proof.cpp src/vita/alice_file.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp src/vita/npc_light.cpp src/vita/camera.cpp src/host/irradiance_bake.cpp)
  target_link_libraries(amr_post_lut_proof amr_core)
endif()

# DM: optional offline LOD sidecar and host quality proof; no core/VM changes.
if(AMR_VITA)
  target_sources(${vita_app} PRIVATE src/vita/scene_lod.cpp src/vita/scene_lod_stream.cpp)
  # Native index packing and BVH selection are render-only hot loops.
  set_source_files_properties(src/vita/scene_lod_stream.cpp PROPERTIES COMPILE_OPTIONS "-O3")
else()
  add_executable(amr_scene_lod_build tools/scene_lod_build.cpp src/vita/scene_lod.cpp src/vita/scene_file.cpp src/vita/camera.cpp third_party/meshoptimizer/simplifier.cpp third_party/meshoptimizer/allocator.cpp)
  add_executable(me_stream_cook tools/me_stream_cook.cpp src/vita/scene_lod.cpp src/vita/scene_file.cpp src/vita/camera.cpp third_party/meshoptimizer/simplifier.cpp third_party/meshoptimizer/allocator.cpp)
  add_executable(me_stream_pack tools/me_stream_pack.cpp src/vita/level_pack.cpp
    src/vita/level_resident.cpp src/vita/scene_lod_stream.cpp src/vita/scene_file.cpp src/vita/scene_lod.cpp src/vita/camera.cpp src/vita/scene_batch.cpp)
  target_link_libraries(me_stream_pack PRIVATE amr_core)
  add_executable(me_mirror_pack tools/me_mirror_pack.cpp src/vita/level_pack.cpp src/vita/scene_file.cpp src/vita/scene_lod.cpp src/vita/camera.cpp src/vita/scene_batch.cpp)
  target_link_libraries(me_mirror_pack PRIVATE amr_core)
  target_link_libraries(me_stream_cook PRIVATE amr_core)
  target_link_libraries(amr_scene_lod_build amr_core)
  add_executable(me_sp01_cook tools/me_sp01_cook.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp)
  target_link_libraries(me_sp01_cook PRIVATE amr_core)
  add_dependencies(me_sp01_cook amr_scene_lod_build)
  option(ME_SETUP_MACOS "Build the Apple Silicon player setup converters with strict floating point" OFF)
  if(APPLE AND ME_SETUP_MACOS)
    # Strict comparisons keep std::min/max as ordered selects on arm64.
    # Propagate the same options to each converter linked against amr_core.
    target_compile_options(amr_core PUBLIC
      -fno-fast-math -ffp-contract=off -ffp-exception-behavior=strict
      -fno-builtin-fmax -fno-builtin-fmaxf -fno-builtin-fmin -fno-builtin-fminf
      -fno-builtin-fma -fno-builtin-fmaf
      "$<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/tools/user_setup/macos_math.h>")
    foreach(tool me_cook_scene me_sp01_cook)
      target_sources(${tool} PRIVATE tools/user_setup/macos_math.cpp)
      target_link_options(${tool} PRIVATE "-Wl,-alias,_me_setup_powf,_powf")
    endforeach()
  endif()
  add_executable(me_image_check tools/me_image_check.cpp src/vita/scene_file.cpp)
  target_link_libraries(me_image_check PRIVATE amr_core)
  add_executable(me_path_view tools/me_path_view.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp src/vita/scene_lod.cpp src/vita/scene_lod_stream.cpp src/vita/camera.cpp src/vita/npc_light.cpp src/vita/alice_file.cpp)
  target_link_libraries(me_path_view PRIVATE amr_core)
  add_executable(me_mirror_view tools/me_mirror_view.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp src/vita/scene_lod.cpp src/vita/scene_lod_stream.cpp src/vita/camera.cpp)
  target_link_libraries(me_mirror_view PRIVATE amr_core)
  add_executable(me_texture_need tools/me_texture_need.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp src/vita/scene_lod.cpp src/vita/scene_lod_stream.cpp src/vita/camera.cpp)
  target_link_libraries(me_texture_need PRIVATE amr_core)
  add_executable(me_beam_cost tools/me_beam_cost.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp src/vita/scene_lod.cpp src/vita/scene_lod_stream.cpp src/vita/camera.cpp)
  target_link_libraries(me_beam_cost PRIVATE amr_core)
  target_sources(amr_unit_tests PRIVATE src/vita/texture_pack.cpp tests/unit/test_me_texture_pack.cpp tests/unit/test_me_stream_pack.cpp)
  target_sources(amr_unit_tests PRIVATE src/vita/level_pack.cpp src/vita/level_resident.cpp tests/unit/test_level_resident.cpp tests/unit/test_level_resident_faults.cpp tests/unit/test_scene_chunk_cook.cpp tests/unit/test_scene_tables.cpp tests/unit/test_device_record.cpp tests/unit/test_heap_log.cpp tests/unit/test_scene_lod.cpp tests/unit/test_scene_lod_stream.cpp tests/unit/test_second_view.cpp src/vita/scene_lod.cpp src/vita/scene_lod_stream.cpp src/vita/scene_file.cpp src/vita/camera.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_helicopter.cpp tests/unit/test_me_image_check.cpp tests/unit/test_me_path_view.cpp tests/unit/test_me_strip_door.cpp tests/unit/test_me_diffuse_budget.cpp tests/unit/test_me_wire_mesh.cpp tests/unit/test_me_beam.cpp tests/unit/test_me_lamp_light.cpp third_party/meshoptimizer/simplifier.cpp third_party/meshoptimizer/allocator.cpp tests/unit/test_me_menus.cpp tests/unit/test_me_chapter_build.cpp tests/unit/test_me_films.cpp tests/unit/test_screen_film.cpp tests/unit/test_me_material_graph.cpp tests/unit/test_me_spread_layer.cpp tests/unit/test_me_scene.cpp tests/unit/test_me_opacity_track.cpp tests/unit/test_me_hud.cpp tests/unit/test_me_riot_shield.cpp tests/unit/test_me_waves.cpp tests/unit/test_me_mirror.cpp
    tests/unit/test_me_save_hud.cpp tests/unit/test_me_ui_pack.cpp src/vita/scene_batch.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_vita_glue.cpp
    src/vita/me_hud_gxm.cpp src/vita/me_ui_gxm.cpp src/vita/me_audio_bridge.cpp tests/unit/test_me_ui_gxm.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_sp01_vita.cpp src/vita/me_sp01_vita.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_fall_death_1to1.cpp tests/unit/test_me_worn_mesh.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_fade.cpp tests/unit/test_me_glass.cpp tests/unit/test_me_voice.cpp
    tests/unit/test_me_kismet_handlers.cpp tests/unit/test_me_kismet_graphs.cpp tests/unit/test_me_loose_bodies.cpp tests/unit/test_me_grab_ends.cpp tests/unit/test_mesh_shapes.cpp
    tests/unit/test_character_light.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_respawn_reload.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_training.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_weapon_visual.cpp tests/unit/test_me_decal_marks.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_stuck_playtest2.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_slide_pose.cpp src/vita/me_characters.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_walking_collision.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_pc_oracle.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_celeste.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_skelmesh.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_boot_perf.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_me_nav_octree.cpp)
endif()
if(NOT AMR_VITA)
  add_executable(amr_scene_lod_bench tools/scene_lod_bench.cpp src/vita/scene_lod.cpp
    src/vita/scene_lod_stream.cpp src/vita/scene_file.cpp src/vita/camera.cpp)
  target_link_libraries(amr_scene_lod_bench amr_core)
  add_executable(amr_scene_lod_proof tools/scene_lod_proof.cpp src/vita/scene_lod.cpp src/vita/scene_file.cpp src/vita/scene_batch.cpp src/vita/camera.cpp src/vita/alice_file.cpp src/vita/npc_light.cpp src/host/irradiance_bake.cpp)
  target_link_libraries(amr_scene_lod_proof amr_core)
endif()
if(AMR_PIPELINE_PROOF AND NOT AMR_VITA)
  target_sources(amr_pipeline_proof PRIVATE src/vita/scene_lod.cpp)
endif()

if(NOT AMR_VITA)
  add_executable(amr_level_collision_probe tools/level_collision_probe.cpp)
  target_link_libraries(amr_level_collision_probe amr_core)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_level_collision.cpp)
  target_include_directories(amr_unit_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
endif()

if(NOT AMR_VITA)
  target_link_libraries(amr_core PUBLIC Threads::Threads)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_async_level_loader.cpp)
endif()

if(NOT AMR_VITA)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_async_package_loader.cpp)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_native_thread.cpp tests/unit/test_thread_layout.cpp)
endif()

# DY activation bundles: portable LZ4 package blocks and zstd-3 ALC1 blocks.
if(AMR_VITA)
  find_library(AMR_ZSTD_LIBRARY zstd REQUIRED)
  find_path(AMR_ZSTD_INCLUDE zstd.h REQUIRED)
  target_include_directories(amr_core PRIVATE ${AMR_ZSTD_INCLUDE})
else()
  find_path(AMR_LZ4_INCLUDE lz4hc.h HINTS /opt/homebrew/include REQUIRED)
  find_library(AMR_LZ4_LIBRARY lz4 HINTS /opt/homebrew/lib REQUIRED)
  target_include_directories(amr_core PRIVATE ${AMR_LZ4_INCLUDE})
  add_executable(me_pack_container tools/me_pack_container.cpp)
  target_include_directories(me_pack_container PRIVATE ${AMR_LZ4_INCLUDE})
  target_link_libraries(me_pack_container PRIVATE amr_core ${AMR_LZ4_LIBRARY})
  add_dependencies(amr_unit_tests me_pack_container)
  set_source_files_properties(tests/unit/test_mepak_vfs.cpp PROPERTIES COMPILE_DEFINITIONS "ME_PACK_TOOL=\"$<TARGET_FILE:me_pack_container>\"")
  target_link_libraries(amr_core PUBLIC ${AMR_LZ4_LIBRARY})
  find_path(AMR_ZSTD_INCLUDE zstd.h HINTS /opt/homebrew/include REQUIRED)
  find_library(AMR_ZSTD_LIBRARY zstd HINTS /opt/homebrew/lib REQUIRED)
  target_include_directories(amr_core PRIVATE ${AMR_ZSTD_INCLUDE})
endif()
target_sources(amr_core PRIVATE src/core/activation_bundle.cpp)
target_link_libraries(amr_core PUBLIC ${AMR_ZSTD_LIBRARY})
if(AMR_VITA)
  # Retained exports use the zstd compressor, whose worker pool needs pthread
  # after zstd on the static link line.
  target_link_libraries(amr_core PUBLIC pthread)
endif()
if(NOT AMR_VITA)
  target_sources(amr_unit_tests PRIVATE tests/unit/test_activation_bundle.cpp)
  add_executable(amr_bundle_cook src/host/amr_bundle_cook.cpp)
  target_link_libraries(amr_bundle_cook amr_core)
  add_library(amr_particle_cooker STATIC src/host/particle_cook.cpp src/host/particle_material.cpp
    third_party/meshoptimizer/simplifier.cpp third_party/meshoptimizer/allocator.cpp)
  target_include_directories(amr_particle_cooker PRIVATE third_party/meshoptimizer)
  target_link_libraries(amr_particle_cooker PUBLIC amr_core)
  add_executable(amr_native_retention_cook src/host/amr_native_retention_cook.cpp)
  target_link_libraries(amr_native_retention_cook PRIVATE amr_core)
  add_executable(amr_particle_cook src/host/amr_particle_cook.cpp)
  target_link_libraries(amr_particle_cook amr_particle_cooker)
  add_executable(amr_particle_cook_tests tests/unit/test_main.cpp tests/unit/test_particle_cook.cpp)
  target_link_libraries(amr_particle_cook_tests amr_particle_cooker)
  add_test(NAME particle_completion_delay COMMAND amr_particle_cook_tests particle_completion_template_delay)
  add_test(NAME particle_cook_format COMMAND amr_particle_cook_tests particle_image)
  add_test(NAME particle_material_resource COMMAND amr_particle_cook_tests particle_material_resource)
  add_test(NAME particle_cook_required_data COMMAND amr_particle_cook_tests particle_retail)
  set_tests_properties(particle_cook_required_data PROPERTIES LABELS "private-data" SKIP_RETURN_CODE 77)
endif()
