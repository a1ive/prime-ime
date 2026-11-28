# SPDX-License-Identifier: MPL-2.0
#
# Build LVGL from PRIME_LVGL_DIR as a static library, configured by
# config/lv_conf.h. LVGL's own CMake files also pull in demos, examples and
# optional C++ parts, so the sources are listed here directly.

file(GLOB_RECURSE PRIME_LVGL_SOURCES CONFIGURE_DEPENDS "${PRIME_LVGL_DIR}/src/*.c")
if(NOT PRIME_LVGL_SOURCES)
  message(FATAL_ERROR "LVGL sources not found in ${PRIME_LVGL_DIR} (set PRIME_LVGL_DIR)")
endif()

add_library(lvgl STATIC ${PRIME_LVGL_SOURCES})
target_include_directories(lvgl SYSTEM PUBLIC
  "${PRIME_LVGL_DIR}"
  "${CMAKE_SOURCE_DIR}/config")
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
# Third-party code: do not drown our own warnings.
target_compile_options(lvgl PRIVATE -w)

if(PRIME_UEFI)
  target_compile_definitions(lvgl PUBLIC PRIME_PLATFORM_UEFI)
  target_link_libraries(lvgl PUBLIC prime_efi_headers)
endif()
