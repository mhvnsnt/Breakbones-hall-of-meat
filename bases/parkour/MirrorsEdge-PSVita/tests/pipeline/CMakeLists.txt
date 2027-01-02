# Optional real game-loop host proof; VitaSDK is used for type declarations only.
set(AMR_PIPELINE_SDK "/Users/anezium/vitasdk" CACHE PATH "VitaSDK headers for host command sink")
add_executable(amr_pipeline_proof game_loop.cpp render_sink.cpp
  ../../src/vita/game_app.cpp ../../src/vita/scene_file.cpp ../../src/vita/camera.cpp
  ../../src/vita/npc_file.cpp ../../src/vita/npc_cull.cpp ../../src/vita/skin_ring.cpp)
target_compile_options(amr_pipeline_proof PRIVATE -idirafter "${AMR_PIPELINE_SDK}/arm-vita-eabi/include")
target_link_libraries(amr_pipeline_proof PRIVATE amr_skin)

# Read-only baseline extraction lives outside git, in the task's proof directory.
set(AMR_PIPELINE_BASELINE_GAME_APP "" CACHE FILEPATH "Captured main game_app.cpp for serial comparison")
if(AMR_PIPELINE_BASELINE_GAME_APP)
  add_executable(amr_pipeline_baseline game_loop.cpp render_sink.cpp
    "${AMR_PIPELINE_BASELINE_GAME_APP}" ../../src/vita/scene_file.cpp ../../src/vita/camera.cpp
    ../../src/vita/npc_file.cpp ../../src/vita/npc_cull.cpp ../../src/vita/skin_ring.cpp)
  target_compile_options(amr_pipeline_baseline PRIVATE -idirafter "${AMR_PIPELINE_SDK}/arm-vita-eabi/include")
  target_link_libraries(amr_pipeline_baseline PRIVATE amr_skin)
endif()
