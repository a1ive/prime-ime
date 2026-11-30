# SPDX-License-Identifier: MPL-2.0
#
# FreeType (plan.md §9.2) from PRIME_FREETYPE_DIR as a static library with
# only the modules PRIME uses (widgets/font/freetype/prime_ftmodule.h) and
# its own system interface (prime_ftsystem.c: no stdio, streams only).

if(NOT EXISTS "${PRIME_FREETYPE_DIR}/src/base/ftbase.c")
  message(FATAL_ERROR "FreeType sources not found in ${PRIME_FREETYPE_DIR} (set PRIME_FREETYPE_DIR)")
endif()

set(_ft "${PRIME_FREETYPE_DIR}/src")
add_library(freetype STATIC
  "${_ft}/base/ftbase.c"
  "${_ft}/base/ftbitmap.c"
  "${_ft}/base/ftdebug.c"
  "${_ft}/base/ftinit.c"
  "${_ft}/base/ftmm.c"
  "${_ft}/base/ftsynth.c"
  "${_ft}/cff/cff.c"
  "${_ft}/psaux/psaux.c"
  "${_ft}/pshinter/pshinter.c"
  "${_ft}/psnames/psnames.c"
  "${_ft}/sfnt/sfnt.c"
  "${_ft}/smooth/smooth.c"
  "${_ft}/truetype/truetype.c"
  "${CMAKE_SOURCE_DIR}/widgets/font/freetype/prime_ftsystem.c")
target_include_directories(freetype SYSTEM PUBLIC
  "${CMAKE_SOURCE_DIR}/widgets/font/freetype"
  "${PRIME_FREETYPE_DIR}/include")
target_compile_definitions(freetype
  PUBLIC "FT_CONFIG_OPTIONS_H=<prime_ftoption.h>" "FT_CONFIG_MODULES_H=<prime_ftmodule.h>"
  PRIVATE FT2_BUILD_LIBRARY)
# Third-party code: do not drown our own warnings.
target_compile_options(freetype PRIVATE -w)
if(PRIME_UEFI)
  target_link_libraries(freetype PRIVATE prime_libc)
endif()
