cmake_minimum_required(VERSION 3.20)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
if(POLICY CMP0169)
    cmake_policy(SET CMP0169 OLD)
endif()
project(tappbox_sim C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(FetchContent)
find_package(PkgConfig REQUIRED)
find_package(CURL REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)

# ------------------------------------------------------------------------------
# 1. LVGL v9.2.2
# ------------------------------------------------------------------------------
set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE PATH "" FORCE)

FetchContent_Declare(
    lvgl
    GIT_REPOSITORY https://github.com/lvgl/lvgl.git
    GIT_TAG v9.2.2
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(lvgl)

target_include_directories(lvgl PUBLIC
    ${SDL2_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_directories(lvgl PUBLIC ${SDL2_LIBRARY_DIRS})
target_link_libraries(lvgl PUBLIC ${SDL2_LIBRARIES})

# ------------------------------------------------------------------------------
# 2. WAMR (wasm-micro-runtime)
# ------------------------------------------------------------------------------
FetchContent_Declare(
    wamr
    GIT_REPOSITORY https://github.com/bytecodealliance/wasm-micro-runtime.git
    GIT_TAG WAMR-2.2.0
    GIT_SHALLOW TRUE
)
FetchContent_Populate(wamr)

set(WAMR_BUILD_PLATFORM "darwin")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|ARM64")
    set(WAMR_BUILD_TARGET "AARCH64")
else()
    set(WAMR_BUILD_TARGET "X86_64")
endif()

set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 0)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_LIBC_BUILTIN 1)
set(WAMR_BUILD_LIBC_WASI 0)
set(WAMR_BUILD_MULTI_MODULE 0)
set(WAMR_BUILD_BULK_MEMORY_OPT 1)
set(WAMR_BUILD_REF_TYPES 0)

set(WAMR_ROOT_DIR ${wamr_SOURCE_DIR})
include(${WAMR_ROOT_DIR}/build-scripts/runtime_lib.cmake)
add_library(vmlib STATIC ${WAMR_RUNTIME_LIB_SOURCE})
target_include_directories(vmlib PUBLIC
    ${WAMR_ROOT_DIR}/core/iwasm/include
    ${WAMR_ROOT_DIR}/core/shared/utils
)

# ------------------------------------------------------------------------------
# 3. cJSON
# ------------------------------------------------------------------------------
set(ENABLE_CJSON_TEST OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ENABLE_CJSON_UTILS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    cjson
    GIT_REPOSITORY https://github.com/DaveGamble/cJSON.git
    GIT_TAG v1.7.18
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(cjson)

# ------------------------------------------------------------------------------
# 4. Simulator Executable (tapp-sim)
# ------------------------------------------------------------------------------
add_executable(tappbox-sim
    src/main.c
    src/tapp_pkg.c
    src/app_manifest.c
    src/launcher.c
    src/wasm_container.c
    src/bridge/bridge.c
    src/bridge/sys_ui.c
    src/bridge/sys_gfx.c
    src/bridge/sys_router.c
    src/bridge/sys_timer.c
    src/bridge/sys_sys.c
    src/bridge/sys_net.c
    src/bridge/sys_tcp.c
    src/bridge/sys_httpd.c
    src/bridge/sys_mqtt.c
    src/bridge/sys_res.c
    src/bridge/sys_audio.c
    src/bridge/sys_asr.c
    src/bridge/sys_tts.c
    src/bridge/sys_ai.c
    src/bridge/sys_lan.c
    src/bridge/sys_admin.c
    src/sys_apps/sys_app_settings.c
    src/sys_apps/sys_app_store.c
    ../sdk/fonts/tapp_font.c
    ../sdk/fonts/font_puhui_16_2.c
)

target_include_directories(tappbox-sim PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/bridge
    ${CMAKE_CURRENT_SOURCE_DIR}/../sdk/fonts
    ${SDL2_INCLUDE_DIRS}
    ${cjson_SOURCE_DIR}
)

target_link_directories(tappbox-sim PRIVATE ${SDL2_LIBRARY_DIRS})
target_link_libraries(tappbox-sim PRIVATE
    lvgl
    vmlib
    cjson
    CURL::libcurl
    ${SDL2_LIBRARIES}
    m
    pthread
)

if(APPLE)
    target_compile_options(tappbox-sim PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
