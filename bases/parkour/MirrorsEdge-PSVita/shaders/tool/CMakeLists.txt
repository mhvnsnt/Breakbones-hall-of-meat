cmake_minimum_required(VERSION 3.16)

# Offline Cg -> GXP compiler for the renderer's shader pair. It is a separate
# Vita app because the compiler (SceShaccCg) only exists on Vita firmware:
# install the VPK in Vita3K, run it, then copy ux0:data/amr/shaders/*.gxp back
# into this folder. See shaders/README.md.
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain")
endif()

project(amr_shadertool C)

include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
add_executable(amr_shadertool main.c)
target_link_libraries(amr_shadertool SceGxm_stub vitashark SceShaccCgExt taihen_stub SceShaccCg_stub
  SceLibKernel_stub SceIofilemgr_stub m)
vita_create_self(eboot.bin amr_shadertool UNSAFE)
file(GLOB uber_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../uber_*.cg" "${CMAKE_CURRENT_SOURCE_DIR}/../light_uber_240_*.cg")
foreach(source IN LISTS uber_sources)
  get_filename_component(name ${source} NAME)
  list(APPEND uber_files FILE ${source} shaders/${name})
endforeach()
vita_create_vpk(amr_shadertool.vpk AMRV00002 eboot.bin VERSION 01.00 NAME "AMR shader tool"
  ${uber_files}
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_v.cg shaders/particle_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_f.cg shaders/particle_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_subuv_f.cg shaders/particle_subuv_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_v.cg shaders/tex_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_vc_v.cg shaders/tex_vc_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_f.cg shaders/tex_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_v.cg shaders/tex_lit_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_air_v.cg shaders/tex_air_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_air_f.cg shaders/tex_air_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_glass_f.cg shaders/tex_glass_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_eye_shadow_f.cg shaders/tex_eye_shadow_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_haze_v.cg shaders/tex_haze_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_lamp_v.cg shaders/tex_lit_lamp_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_vc_lamp_v.cg shaders/tex_vc_lamp_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_emission_v.cg shaders/tex_emission_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_reflection_v.cg shaders/tex_reflection_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_haze_f.cg shaders/tex_haze_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_lamp_f.cg shaders/tex_lit_lamp_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_lamp_srgb_f.cg shaders/tex_lit_lamp_srgb_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_vc_lamp_f.cg shaders/tex_vc_lamp_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_emission_f.cg shaders/tex_emission_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_reflection_f.cg shaders/tex_reflection_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_f.cg shaders/tex_lit_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_v.cg shaders/tex_char_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_f.cg shaders/tex_char_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_f_lean.cg shaders/tex_lit_f_lean.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_f_lean.cg shaders/tex_char_f_lean.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_screen_f.cg shaders/tex_screen_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_paint_v.cg shaders/tex_paint_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_paint_f.cg shaders/tex_paint_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_f_post.cg shaders/tex_lit_f_post.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_f_post.cg shaders/tex_char_f_post.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_post_lut_f.cg shaders/grade_post_lut_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_w1_lut_f.cg shaders/grade_w1_lut_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_direct_f.cg shaders/grade_direct_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_w1_lut_fade_f.cg shaders/grade_w1_lut_fade_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_w1_lut_death_f.cg shaders/grade_w1_lut_death_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_w1_lut_death_flat_f.cg shaders/grade_w1_lut_death_flat_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../sun_haze_f.cg shaders/sun_haze_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../haze_mesh_v.cg shaders/haze_mesh_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../haze_mesh_f.cg shaders/haze_mesh_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../taps_v.cg shaders/taps_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../speed3_v.cg shaders/speed3_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_speed_direct_f.cg shaders/grade_speed_direct_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_speed3_direct_f.cg shaders/grade_speed3_direct_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../light_speed_direct_f.cg shaders/light_speed_direct_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../light_speed3_direct_f.cg shaders/light_speed3_direct_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../lens_taps_f.cg shaders/lens_taps_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../lens_blur_f.cg shaders/lens_blur_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../lens_join_f.cg shaders/lens_join_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_hit_direct_f.cg shaders/grade_hit_direct_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_hit_bare_f.cg shaders/grade_hit_bare_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../taser_field_f.cg shaders/taser_field_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_taser_direct_f.cg shaders/grade_taser_direct_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../glow_f.cg shaders/glow_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../glow_blur_f.cg shaders/glow_blur_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../glow_root_f.cg shaders/glow_root_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../glow_join_f.cg shaders/glow_join_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../fog_f.cg shaders/fog_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../charged_f.cg shaders/charged_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../over_fall_v.cg shaders/over_fall_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../over_fall_f.cg shaders/over_fall_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../over_fall_light_f.cg shaders/over_fall_light_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../over_scope_f.cg shaders/over_scope_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../fog4_f.cg shaders/fog4_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../fog2_f.cg shaders/fog2_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_light_fog_f.cg shaders/grade_light_fog_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../light_speed_fog_f.cg shaders/light_speed_fog_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../light_speed3_fog_f.cg shaders/light_speed3_fog_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_light_direct_f.cg shaders/grade_light_direct_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../speed_v.cg shaders/speed_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_speed_f.cg shaders/grade_speed_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_light_speed_f.cg shaders/grade_light_speed_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../glare_gather_f.cg shaders/glare_gather_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../glare_across_f.cg shaders/glare_across_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../glare_down_f.cg shaders/glare_down_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../hit_v.cg shaders/hit_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_hit_f.cg shaders/grade_hit_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_hit_fade_f.cg shaders/grade_hit_fade_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_hit_death_f.cg shaders/grade_hit_death_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../hit_taser_v.cg shaders/hit_taser_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_hit_taser_f.cg shaders/grade_hit_taser_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../lens_gather_f.cg shaders/lens_gather_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../lens_across_f.cg shaders/lens_across_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../lens_down_f.cg shaders/lens_down_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_light_f.cg shaders/grade_light_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_light_fade_f.cg shaders/grade_light_fade_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_light_death_f.cg shaders/grade_light_death_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_w1_f.cg shaders/grade_w1_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_f_nograde.cg shaders/tex_char_f_nograde.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_f_nograde.cg shaders/tex_lit_f_nograde.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../grade_post_f.cg shaders/grade_post_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_f_opaque.cg shaders/tex_f_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_f_opaque.cg shaders/tex_lit_f_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_f_lean_opaque.cg shaders/tex_lit_f_lean_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_f_post_opaque.cg shaders/tex_lit_f_post_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_half_f.cg shaders/tex_lit_half_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_half_srgb_f.cg shaders/tex_lit_half_srgb_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_lit_f_nograde_opaque.cg shaders/tex_lit_f_nograde_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_f_opaque.cg shaders/tex_char_f_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_f_lean_opaque.cg shaders/tex_char_f_lean_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_f_post_opaque.cg shaders/tex_char_f_post_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_char_f_nograde_opaque.cg shaders/tex_char_f_nograde_opaque.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_beam_v.cg shaders/tex_beam_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_beam_f.cg shaders/tex_beam_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_beam_noise_v.cg shaders/tex_beam_noise_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_beam_noise_f.cg shaders/tex_beam_noise_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_beam_plane_f.cg shaders/tex_beam_plane_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_beam_slow_f.cg shaders/tex_beam_slow_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_beam_noise_slow_f.cg shaders/tex_beam_noise_slow_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_decal_f.cg shaders/tex_decal_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_decal_bright_f.cg shaders/tex_decal_bright_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_add_f.cg shaders/tex_add_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_look_v.cg shaders/particle_look_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_smoke_f.cg shaders/particle_smoke_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_smoke2_f.cg shaders/particle_smoke2_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_join_v.cg shaders/particle_join_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_join_f.cg shaders/particle_join_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_clear_f.cg shaders/particle_clear_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_look_mesh_v.cg shaders/particle_look_mesh_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_look_f.cg shaders/particle_look_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_look2_f.cg shaders/particle_look2_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_look_behind_f.cg shaders/particle_look_behind_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../particle_look2_behind_f.cg shaders/particle_look2_behind_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_waves_f.cg shaders/tex_waves_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_mirror_f.cg shaders/tex_mirror_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_move_lit_v.cg shaders/tex_move_lit_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_move_vc_v.cg shaders/tex_move_vc_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_water_v.cg shaders/tex_water_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_water_f.cg shaders/tex_water_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_water_distort_f.cg shaders/tex_water_distort_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../distort_add_v.cg shaders/distort_add_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../distort_add_f.cg shaders/distort_add_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../distort_apply_f.cg shaders/distort_apply_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_flare_v.cg shaders/tex_flare_v.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_flare_f.cg shaders/tex_flare_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../tex_flare_two_f.cg shaders/tex_flare_two_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../ui_column_f.cg shaders/ui_column_f.cg
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/../ui_veil_f.cg shaders/ui_veil_f.cg)
