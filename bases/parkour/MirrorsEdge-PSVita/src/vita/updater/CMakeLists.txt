# Keep the network stack and its SDK packages out of the game's link.
set(ME_UPDATER_DEPS "${CMAKE_BINARY_DIR}/updater-deps" CACHE PATH "Private VitaSDK package cache")
execute_process(COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/deps.sh" "${ME_UPDATER_DEPS}"
                RESULT_VARIABLE deps_result)
if(NOT deps_result EQUAL 0)
  if(ME_VITA_UPDATER STREQUAL "AUTO" AND deps_result EQUAL 10)
    message(WARNING "Updater packages unavailable. Building offline without the updater.")
    return()
  endif()
  message(FATAL_ERROR "Cannot prepare verified Vita updater dependencies")
endif()
set(sdk "${ME_UPDATER_DEPS}/arm-vita-eabi")
add_executable(me_updater dialog.c network.c archive.c github_json.c sha256.c
               url_allowlist.c version.c vpk_install.c)
target_compile_definitions(me_updater PRIVATE ME_VITA_APP_VER="${ME_VITA_APP_VER}"
                           ME_COOKED_REVISION="${AMR_COLLISION_REVISION}")
target_compile_options(me_updater PRIVATE -mcpu=cortex-a9 -ffp-contract=off -ffunction-sections
                       -fdata-sections -Wall -Wextra -Werror)
target_include_directories(me_updater BEFORE PRIVATE "${sdk}/include")
# The SELF converter reads this symbol after the ELF linker has run.
target_link_options(me_updater PRIVATE -Wl,--gc-sections -Wl,-u,sceUserMainThreadStackSize)
target_link_libraries(me_updater PRIVATE
  "${sdk}/lib/libcurl.a" "${sdk}/lib/libmbedtls.a" "${sdk}/lib/libmbedx509.a"
  "${sdk}/lib/libmbedcrypto.a" z zstd m pthread SceRtc_stub SceSysmem_stub SceKernelThreadMgr_stub
  SceKernelModulemgr_stub SceIofilemgr_stub SceProcessmgr_stub SceLibKernel_stub SceNet_stub
  SceNetCtl_stub SceSysmodule_stub SceCommonDialog_stub SceAppMgr_stub SceAppUtil_stub
  SceDisplay_stub SceGxm_stub)
vita_create_self(updater.self me_updater UNSAFE)
