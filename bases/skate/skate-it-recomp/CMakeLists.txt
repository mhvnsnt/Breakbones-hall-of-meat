cmake_minimum_required(VERSION 3.20)
project(SkateItRecomp CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(GAME_DIR "${CMAKE_SOURCE_DIR}/game/RVSP69" CACHE PATH "Extracted data partition (contains sys/main.dol)")
set(DECOMP_SYMBOLS "${CMAKE_SOURCE_DIR}/external/Skate-It-Decompilation/config/RVSE69/symbols.txt" CACHE FILEPATH "Symbol map used to name functions in logs (optional)")
if(NOT EXISTS "${DECOMP_SYMBOLS}")
  set(DECOMP_SYMBOLS "-")
endif()
option(SKATEIT_GAME_MODULE "Build the program of the releases: without game code, it builds and loads a game module (see tools/package.py)" OFF)
option(SKATEIT_HEADLESS "Build without a window/renderer (boot testing)" OFF)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# ---------------------------------------------------------------------------
# Code generation: main.dol -> C++ (done at configure time; re-run cmake or
# build the `regen` target after changing tools/ or config/).
# ---------------------------------------------------------------------------
set(GEN_DIR "${CMAKE_BINARY_DIR}/generated")
set(FUNCS_JSON "${CMAKE_BINARY_DIR}/functions.json")
set(DOL "${GAME_DIR}/sys/main.dol")
if(NOT SKATEIT_GAME_MODULE AND NOT EXISTS "${DOL}")
  message(FATAL_ERROR "main.dol not found at ${DOL}. Extract the game first (see README) or set -DGAME_DIR=...")
endif()

set(GEN_INPUTS
  "${DOL}" "${CMAKE_SOURCE_DIR}/config/hle.txt"
  "${CMAKE_SOURCE_DIR}/tools/analyze.py" "${CMAKE_SOURCE_DIR}/tools/recomp.py"
  "${CMAKE_SOURCE_DIR}/tools/ppc.py" "${CMAKE_SOURCE_DIR}/tools/dol.py")
set(NEED_GEN FALSE)
if(NOT EXISTS "${GEN_DIR}/sources.cmake")
  set(NEED_GEN TRUE)
else()
  foreach(in ${GEN_INPUTS})
    if("${in}" IS_NEWER_THAN "${GEN_DIR}/sources.cmake")
      set(NEED_GEN TRUE)
    endif()
  endforeach()
endif()
if(SKATEIT_GAME_MODULE)
  execute_process(
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/game_module.py" host "${CMAKE_SOURCE_DIR}/config/hle.txt" "${GEN_DIR}"
    COMMAND_ERROR_IS_FATAL ANY)
elseif(NEED_GEN)
  message(STATUS "Recompiling ${DOL} ...")
  execute_process(
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/analyze.py" "${DOL}" "${DECOMP_SYMBOLS}" "${FUNCS_JSON}"
    RESULT_VARIABLE r1)
  if(NOT r1 EQUAL 0)
    message(FATAL_ERROR "analyze.py failed")
  endif()
  execute_process(
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/recomp.py" "${DOL}" "${FUNCS_JSON}" "${CMAKE_SOURCE_DIR}/config/hle.txt" "${GEN_DIR}"
    RESULT_VARIABLE r2)
  if(NOT r2 EQUAL 0)
    message(FATAL_ERROR "recomp.py failed")
  endif()
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${GEN_INPUTS})
include("${GEN_DIR}/sources.cmake")

add_custom_target(regen
  COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/analyze.py" "${DOL}" "${DECOMP_SYMBOLS}" "${FUNCS_JSON}"
  COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/recomp.py" "${DOL}" "${FUNCS_JSON}" "${CMAKE_SOURCE_DIR}/config/hle.txt" "${GEN_DIR}"
  COMMENT "Regenerating recompiled code")

# ---------------------------------------------------------------------------
# Recompiled guest code
# ---------------------------------------------------------------------------
add_library(guest STATIC ${PPC_RECOMP_SOURCES})
target_include_directories(guest PUBLIC runtime/include "${GEN_DIR}")
if(SKATEIT_GAME_MODULE)
  target_compile_definitions(guest PUBLIC SKATEIT_GAME_MODULE)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(guest PRIVATE -O2 -fwrapv -fno-strict-aliasing -w)
endif()

# ---------------------------------------------------------------------------
# Runtime
# ---------------------------------------------------------------------------
set(RUNTIME_SOURCES
  runtime/src/main.cpp
  runtime/src/log.cpp
  runtime/src/memory.cpp
  runtime/src/fiber.cpp
  runtime/src/cpu.cpp
  runtime/src/os_hle.cpp
  runtime/src/boot.cpp
  runtime/src/hw/hw.cpp
  runtime/src/hw/ipc.cpp
  runtime/src/hw/disc.cpp
  runtime/src/hw/stategraph.cpp
  runtime/src/hw/wiimote.cpp
  runtime/src/config.cpp
  runtime/src/profiler.cpp
  runtime/src/game_hooks.cpp
  runtime/src/ax_hle.cpp
  runtime/src/gx/cp.cpp
)
if(SKATEIT_HEADLESS)
  list(APPEND RUNTIME_SOURCES runtime/src/gx/render_null.cpp runtime/src/audio_null.cpp)
else()
  list(APPEND RUNTIME_SOURCES
    runtime/src/audio_sdl.cpp
    runtime/src/host_input.cpp
    runtime/src/flickit.cpp
    runtime/src/input_script.cpp
    runtime/src/overlay.cpp
    runtime/src/gx/gl.cpp
    runtime/src/gx/texdecode.cpp
    runtime/src/gx/vtxload.cpp
    runtime/src/gx/shadergen.cpp
    runtime/src/gx/prompts.cpp
    runtime/src/gx/render_gl.cpp)
endif()

if(SKATEIT_GAME_MODULE)
  list(APPEND RUNTIME_SOURCES runtime/src/game_setup.cpp)
endif()

if(NOT SKATEIT_HEADLESS)
  # Window/taskbar icon: dist/skateit-recomp.png embedded as a byte array.
  set(ICON_DIR "${CMAKE_SOURCE_DIR}/dist")
  set(ICON_PNG "${ICON_DIR}/skateit-recomp.png")
  set(ICON_CPP "${CMAKE_BINARY_DIR}/app_icon_data.cpp")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ICON_PNG}")
  file(READ "${ICON_PNG}" icon_hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," icon_bytes "${icon_hex}")
  file(WRITE "${ICON_CPP}.tmp"
    "#include <cstddef>\nextern const unsigned char g_app_icon_png[] = {${icon_bytes}};\n"
    "extern const size_t g_app_icon_png_size = sizeof(g_app_icon_png);\n")
  file(COPY_FILE "${ICON_CPP}.tmp" "${ICON_CPP}" ONLY_IF_DIFFERENT)
  list(APPEND RUNTIME_SOURCES "${ICON_CPP}" runtime/src/app_icon.cpp)
  if(WIN32)
    # Explorer / taskbar icon of the .exe itself.
    enable_language(RC)
    file(WRITE "${CMAKE_BINARY_DIR}/skateit.rc" "1 ICON \"${ICON_DIR}/skateit-recomp.ico\"\n1 24 \"${CMAKE_SOURCE_DIR}/dist/windows.manifest\"\n")
    list(APPEND RUNTIME_SOURCES "${CMAKE_BINARY_DIR}/skateit.rc")
  endif()
endif()

add_executable(skateit ${RUNTIME_SOURCES})
target_include_directories(skateit PRIVATE runtime/src)
target_link_libraries(skateit PRIVATE guest)
if(NOT SKATEIT_HEADLESS)
  if(NOT SKATEIT_GAME_MODULE)  # releases carry their own SDL3
    find_package(SDL3 CONFIG QUIET)
  endif()
  if(NOT SDL3_FOUND)
    # No system SDL3 (e.g. Windows / cross builds): build it from source.
    include(FetchContent)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(SDL3
      URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz
      URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)
    FetchContent_MakeAvailable(SDL3)
  endif()
  target_link_libraries(skateit PRIVATE SDL3::SDL3)

  # Dear ImGui for the settings menu.
  include(FetchContent)
  FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.92.5.tar.gz
    URL_HASH SHA256=0eb50fe9aeba1a51f96b5843c7f630a32ed2e9362d693c61b87e4fa870cf826d)
  FetchContent_MakeAvailable(imgui)
  add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
  target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
  target_link_libraries(imgui PUBLIC SDL3::SDL3)
  target_link_libraries(skateit PRIVATE imgui)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(skateit PRIVATE -fwrapv -fno-strict-aliasing -Wall -Wno-unused-function)
endif()
if(SKATEIT_GAME_MODULE)
  set_target_properties(skateit PROPERTIES OUTPUT_NAME skateit-recomp WIN32_EXECUTABLE ON)
endif()
if(WIN32)
  target_link_options(skateit PRIVATE -static -static-libgcc -static-libstdc++)
else()
  if(SKATEIT_GAME_MODULE)
    target_link_options(skateit PRIVATE -static-libgcc -static-libstdc++)
  endif()
  find_package(Threads REQUIRED)
  target_link_libraries(skateit PRIVATE Threads::Threads)
endif()
