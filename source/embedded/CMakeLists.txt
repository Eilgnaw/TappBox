# TappBox TuyaOpen T5AI Firmware (WAMR + LVGL v9)
set(APP_PATH ${CMAKE_CURRENT_LIST_DIR})
get_filename_component(APP_NAME ${APP_PATH} NAME)

aux_source_directory(${APP_PATH}/src APP_SRC)
set(APP_INC ${APP_PATH}/include)
set(TAPP_FONTS_DIR ${APP_PATH}/../../sdk/fonts)
set(TAPP_FONT_SRC
    ${TAPP_FONTS_DIR}/tapp_font.c
    ${TAPP_FONTS_DIR}/font_puhui_16_2.c
)

# WAMR 2.2.0 Classic Interpreter + Builtin Libc + PSRAM Allocator
set(WAMR_BUILD_PLATFORM "tuyaopen")
set(WAMR_BUILD_TARGET "THUMBV7_VFP")
set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 0)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_LIBC_BUILTIN 1)
set(WAMR_BUILD_LIBC_WASI 0)
set(WAMR_BUILD_MULTI_MODULE 0)
set(WAMR_BUILD_BULK_MEMORY_OPT 1)
set(WAMR_BUILD_REF_TYPES 0)
set(WAMR_BUILD_INVOKE_NATIVE_GENERAL 0)
set(WAMR_ROOT_DIR ${APP_PATH}/third_party/wamr)

include(${WAMR_ROOT_DIR}/build-scripts/runtime_lib.cmake)

add_library(${EXAMPLE_LIB})
message(STATUS "TappBox Embedded Firmware: ${APP_PATH}")

target_sources(${EXAMPLE_LIB}
    PRIVATE
        ${APP_SRC}
        ${TAPP_FONT_SRC}
        ${WAMR_RUNTIME_LIB_SOURCE}
)

set_source_files_properties(
    ${WAMR_ROOT_DIR}/core/iwasm/common/arch/invokeNative_thumb_vfp.s
    PROPERTIES COMPILE_OPTIONS "-mcpu=cortex-m33+nodsp;-mfpu=fpv5-sp-d16;-mfloat-abi=hard;-mthumb"
)

target_include_directories(${EXAMPLE_LIB}
    PRIVATE
        ${APP_INC}
        ${TAPP_FONTS_DIR}
        ${WAMR_ROOT_DIR}/core/iwasm/include
        ${WAMR_ROOT_DIR}/core/shared/utils
        ${WAMR_ROOT_DIR}/core/shared/platform/include
        ${WAMR_ROOT_DIR}/core/shared/platform/tuyaopen
)

target_compile_options(${EXAMPLE_LIB}
    PRIVATE
        -Wno-unused-parameter
        -Wno-unused-function
        -Wno-sign-compare
)
