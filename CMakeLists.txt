# SPDX-License-Identifier: MPL-2.0
#
# PRIME (PRe-boot Input MEthod)
#
#   UEFI:     cmake --preset uefi-x64   (or uefi-aa64), see README.md
#   Desktop:  cmake --preset sdl        (SDL3 test build + unit tests)
#
# Both builds produce a staging directory (build/<preset>/stage) laid out
# like EFI\PRIME\ on the ESP: applications, prime.ini, layouts/, fonts/,
# licenses/.

cmake_minimum_required(VERSION 3.21)
project(prime VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(DEFINED PRIME_UEFI_ARCH)
  set(PRIME_UEFI ON)
  set(PRIME_PLATFORM uefi)
  # Generic/Clang can leave the Release flags empty for Windows ABI targets.
  # Optimize all firmware targets while keeping assertions enabled.
  add_compile_options($<$<CONFIG:Release>:-O2> $<$<CONFIG:Release>:-UNDEBUG>)

  # The Generic platform leaves the depfile flags empty for clang on a
  # Windows host while Ninja still expects a GCC-style depfile, so header
  # changes did not rebuild dependent objects (stale struct layouts).
  if(NOT CMAKE_DEPFILE_FLAGS_C)
    set(CMAKE_DEPFILE_FLAGS_C "-MD -MT <DEP_TARGET> -MF <DEP_FILE>")
  endif()
else()
  set(PRIME_UEFI OFF)
  set(PRIME_PLATFORM sdl)
  if(WIN32)
    # fopen/sscanf "deprecation" warnings of the Microsoft CRT.
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  endif()
endif()

# What a non-UEFI build contains. The win-* presets build only the core and
# PrimeTsf.dll (plan.md §7.4); the x86 / ARM64 ones take the data files from
# the x64 build.
if(PRIME_UEFI)
  option(PRIME_COMPRESS_ASSETS "Stage Zstd dictionaries and Unifont for UEFI" ON)
  set(PRIME_DESKTOP OFF)
  set(PRIME_WINDOWS_IME OFF)
  set(PRIME_BUILD_DATA ON)
else()
  option(PRIME_DESKTOP "Build the LVGL / SDL3 applications and the tests" ON)
  set(_prime_ime_default OFF)
  if(WIN32)
    set(_prime_ime_default ON)
  endif()
  option(PRIME_WINDOWS_IME "Build PrimeTsf.dll, the Windows TSF input method" ${_prime_ime_default})
  option(PRIME_BUILD_DATA "Build dictionaries, fonts and the staging directory" ON)
endif()
if(PRIME_UEFI OR PRIME_DESKTOP)
  set(PRIME_APPS ON)
else()
  set(PRIME_APPS OFF)
endif()
if(PRIME_WINDOWS_IME)
  enable_language(CXX)
  enable_language(RC)
endif()

# Upstream sources (plan.md 5.1): git submodules in deps/, release archives
# in ref/ (scripts/fetch-deps.ps1).
set(PRIME_DEPS_DIR "${CMAKE_SOURCE_DIR}/deps" CACHE PATH "Directory with the upstream git submodules")
set(PRIME_REF_DIR "${CMAKE_SOURCE_DIR}/ref" CACHE PATH "Directory with the upstream release archives (EDK2, Unifont, YY-Thunks)")
set(PRIME_LVGL_DIR "${PRIME_DEPS_DIR}/lvgl" CACHE PATH "LVGL source tree")
set(PRIME_EDK2_DIR "${PRIME_REF_DIR}/edk2-stable202611" CACHE PATH "EDK2 tree (only MdePkg/Include is used)")
set(PRIME_SDL_DIR "${PRIME_DEPS_DIR}/SDL" CACHE PATH "SDL3 source tree")
set(PRIME_MD4C_DIR "${PRIME_DEPS_DIR}/md4c" CACHE PATH "MD4C source tree (Markdown parser)")
set(PRIME_FREETYPE_DIR "${PRIME_DEPS_DIR}/freetype" CACHE PATH "FreeType source tree (outline fonts)")
set(PRIME_UNIFONT_DIR "${PRIME_REF_DIR}/unifont-18.0.01" CACHE PATH "GNU Unifont source release")
set(PRIME_UNIFONT_VERSION "18.0.01" CACHE STRING "GNU Unifont version")
set(PRIME_NOTO_CJK_FONT "${PRIME_REF_DIR}/NotoSansCJK.ttc" CACHE FILEPATH "Noto Sans CJK Super OTC (optional; staged as fonts/NotoSansCJK.ttc)")
set(PRIME_YY_THUNKS_DIR "${PRIME_REF_DIR}/YY-Thunks-1.2.3" CACHE PATH "YY-Thunks Lib package (PrimeTsf.dll on Windows 7)")
set(PRIME_RIME_WUBI_DIR "${PRIME_DEPS_DIR}/rime-wubi" CACHE PATH "rime-wubi checkout (wubi86 table)")
set(PRIME_RIME_LUNA_DIR "${PRIME_DEPS_DIR}/rime-luna-pinyin" CACHE PATH "rime-luna-pinyin checkout (Pinyin readings)")
set(PRIME_RIME_ESSAY_DIR "${PRIME_DEPS_DIR}/rime-essay" CACHE PATH "rime-essay checkout (vocabulary, Traditional)")
set(PRIME_RIME_ESSAY_SIMP_DIR "${PRIME_REF_DIR}/rime-essay-simp" CACHE PATH "rime-essay-simp checkout (vocabulary, Simplified)")
set(PRIME_OPENCC_DIR "${PRIME_DEPS_DIR}/OpenCC" CACHE PATH "OpenCC checkout (t2s tables)")
set(PRIME_RIME_CANGJIE_DIR "${PRIME_DEPS_DIR}/rime-cangjie" CACHE PATH "rime-cangjie checkout (Cangjie 5)")
set(PRIME_RIME_QUICK_DIR "${PRIME_DEPS_DIR}/rime-quick" CACHE PATH "rime-quick checkout (Quick 5)")
set(PRIME_RIME_CANTONESE_DIR "${PRIME_DEPS_DIR}/rime-cantonese" CACHE PATH "rime-cantonese checkout (Jyutping)")
set(PRIME_PINYIN_VOCABULARY "essay" CACHE STRING "Vocabulary of the pinyin dictionary: essay (+ OpenCC t2s) or essay-simp")
set_property(CACHE PRIME_PINYIN_VOCABULARY PROPERTY STRINGS essay essay-simp)
set(PRIME_DEPLOY_DIR "${CMAKE_SOURCE_DIR}/qemu/uefi" CACHE PATH "ESP root used by the 'deploy' target (UEFI builds)")

set(PRIME_STAGE_DIR "${CMAKE_BINARY_DIR}/stage")
set(PRIME_ASSET_DIR "${PRIME_STAGE_DIR}")
set(PRIME_ZSTD_DIR "${PRIME_DEPS_DIR}/zstd" CACHE PATH "Zstandard source tree")
if(PRIME_UEFI AND PRIME_COMPRESS_ASSETS)
  set(PRIME_ASSET_DIR "${CMAKE_BINARY_DIR}/raw")
endif()

function(prime_warnings target)
  target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-Wall -Wextra
    -Wno-unused-parameter -Wno-missing-field-initializers>)
endfunction()

# ---------------------------------------------------------------- UEFI base

# EDK2 headers (MdePkg/Include only). The desktop build uses them too: the
# protocol code (protocol/) runs in-process there.
if(PRIME_UEFI)
  if(PRIME_UEFI_ARCH STREQUAL "x64")
    set(_edk2_arch X64)
    set(PRIME_EFI_ARCH_SUFFIX X64)
  else()
    set(_edk2_arch AArch64)
    set(PRIME_EFI_ARCH_SUFFIX AA64)
  endif()
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
  set(_edk2_arch AArch64)
else()
  set(_edk2_arch X64)
endif()
if(PRIME_APPS)
  if(NOT EXISTS "${PRIME_EDK2_DIR}/MdePkg/Include/Uefi.h")
    message(FATAL_ERROR "EDK2 headers not found in ${PRIME_EDK2_DIR} (set PRIME_EDK2_DIR)")
  endif()
  add_library(prime_efi_headers INTERFACE)
  target_include_directories(prime_efi_headers SYSTEM INTERFACE
    "${PRIME_EDK2_DIR}/MdePkg/Include"
    "${PRIME_EDK2_DIR}/MdePkg/Include/${_edk2_arch}"
    "${CMAKE_SOURCE_DIR}/platform/uefi")
endif()

if(PRIME_UEFI)

  # Freestanding libc shim (plan.md 9.3).
  add_library(prime_libc STATIC
    libc/src/printf.c
    libc/src/setjmp.c
    libc/src/stdlib.c
    libc/src/string.c
    libc/src/uefi.c)
  target_include_directories(prime_libc PUBLIC libc/include)
  target_link_libraries(prime_libc PRIVATE prime_efi_headers)
  target_compile_options(prime_libc PRIVATE -fno-builtin)
  prime_warnings(prime_libc)
endif()

# ------------------------------------------------------------- IME core

# libprime.a: no dependency on UEFI, LVGL or the platform layer.
add_library(prime STATIC
  core/candidate.c
  core/context.c
  core/dictionary.c
  core/ini.c
  core/keymap.c
  core/layout.c
  core/punct.c
  core/trie.c
  core/userdict.c
  core/utf8.c
  engines/phonetic/phonetic.c
  engines/phonetic/double_pinyin.c
  engines/mixed/mixed.c
  engines/mixed/reverse.c
  engines/japanese/japanese.c
  engines/japanese/kkc.c
  engines/japanese/romaji.c
  engines/hangul/hangul.c
  engines/table/table.c)
target_include_directories(prime PUBLIC include PRIVATE core)
prime_warnings(prime)

# ------------------------------------------------------------- protocol

# EFI_PRIME_PROTOCOL over the engine (service) and the application side
# (client), plan.md §6. Both builds use it; only UEFI can find a driver.
if(PRIME_APPS)
  add_library(prime_protocol STATIC protocol/service.c protocol/client.c)
  target_include_directories(prime_protocol PUBLIC protocol)
  target_link_libraries(prime_protocol PUBLIC prime prime_efi_headers)
  prime_warnings(prime_protocol)
endif()
if(PRIME_UEFI)
  # Time and files shared by the applications' platform layer and PrimeDxe.
  add_library(prime_uefi_base STATIC platform/uefi/uefi_base.c)
  target_include_directories(prime_uefi_base PUBLIC platform/uefi)
  target_link_libraries(prime_uefi_base PUBLIC prime prime_efi_headers prime_libc)
  prime_warnings(prime_uefi_base)
  if(PRIME_COMPRESS_ASSETS)
    include(cmake/zstd.cmake)
    target_sources(prime_uefi_base PRIVATE platform/common/prime_unpack.c)
    target_include_directories(prime_uefi_base PRIVATE platform/common)
    target_compile_definitions(prime_uefi_base PRIVATE PRIME_COMPRESS_ASSETS)
    target_link_libraries(prime_uefi_base PRIVATE prime_zstd)
  endif()
  target_compile_definitions(prime_protocol PRIVATE PRIME_CLIENT_UEFI)
  target_link_libraries(prime_protocol PUBLIC prime_uefi_base)
endif()

# ---------------------------------------------------- host tools

# dicttool builds *.dict files on the build machine (plan.md §5.2).
if(PRIME_UEFI)
  # Cross build: compile it as a separate host project.
  include(ExternalProject)
  set(PRIME_HOST_C_COMPILER "clang" CACHE STRING "Host C compiler for build tools")
  set(_host_dir "${CMAKE_BINARY_DIR}/host-tools")
  set(_host_suffix "")
  if(CMAKE_HOST_WIN32)
    set(_host_suffix ".exe")
  endif()
  set(PRIME_DICTTOOL "${_host_dir}/dicttool${_host_suffix}")
  set(_host_outputs "${PRIME_DICTTOOL}")
  set(_pack_args -DPRIME_COMPRESS_ASSETS=${PRIME_COMPRESS_ASSETS})
  if(PRIME_COMPRESS_ASSETS)
    set(PRIME_PACK "${_host_dir}/prime_pack${_host_suffix}")
    list(APPEND _host_outputs "${PRIME_PACK}")
    list(APPEND _pack_args "-DPRIME_ZSTD_DIR:PATH=${PRIME_ZSTD_DIR}")
  endif()
  ExternalProject_Add(dicttool_host
    SOURCE_DIR "${CMAKE_SOURCE_DIR}/tools/dicttool"
    BINARY_DIR "${_host_dir}"
    CMAKE_ARGS -DCMAKE_C_COMPILER=${PRIME_HOST_C_COMPILER} -DCMAKE_BUILD_TYPE=Release ${_pack_args}
    INSTALL_COMMAND ""
    BUILD_ALWAYS ON
    BUILD_BYPRODUCTS ${_host_outputs}
    USES_TERMINAL_BUILD ON)
  # Target plus file dependency: dictionaries are rebuilt when dicttool
  # (and thus possibly the format) changes.
  set(PRIME_DICTTOOL_DEP dicttool_host "${PRIME_DICTTOOL}")
elseif(PRIME_APPS OR PRIME_BUILD_DATA)
  add_subdirectory(tools/dicttool)
  set(PRIME_DICTTOOL "$<TARGET_FILE:dicttool>")
  set(PRIME_DICTTOOL_DEP dicttool)
endif()

# ----------------------------------------------------------------- LVGL

if(PRIME_APPS)
include(cmake/lvgl.cmake)

# ------------------------------------------------------------- FreeType

include(cmake/freetype.cmake)

# ----------------------------------------------------------------- MD4C

# Markdown parser of the Notepad preview (plan.md §8.2). entity.c (from
# md4c-html) decodes named entities.
if(NOT EXISTS "${PRIME_MD4C_DIR}/src/md4c.c")
  message(FATAL_ERROR "MD4C sources not found in ${PRIME_MD4C_DIR} (set PRIME_MD4C_DIR)")
endif()
include(cmake/md4c-source.cmake)
add_library(md4c STATIC "${PRIME_MD4C_SOURCE}" "${PRIME_MD4C_DIR}/src/entity.c")
target_include_directories(md4c SYSTEM PUBLIC "${PRIME_MD4C_DIR}/src")
target_compile_definitions(md4c PUBLIC MD4C_USE_UTF8)
target_compile_options(md4c PRIVATE -w)
if(PRIME_UEFI)
  target_link_libraries(md4c PRIVATE prime_libc)
endif()

# Markdown document model (no LVGL; also linked into test_core).
add_library(prime_md STATIC widgets/markdown/prime_md.c)
target_include_directories(prime_md PUBLIC widgets/markdown)
target_link_libraries(prime_md PUBLIC prime md4c)
prime_warnings(prime_md)

# ------------------------------------------------------------- platform

add_library(prime_platform STATIC
  platform/common/prime_common.c
  platform/common/prime_indev.c
  widgets/font/prime_fontfile.c
  widgets/font/prime_fontset.c
  widgets/font/prime_ftfont.c
  widgets/font/prime_unifont.c
  widgets/ime/prime_ime_ui.c
  widgets/markdown/prime_markdown.c
  widgets/textedit/prime_textbuf.c
  widgets/textedit/prime_textcodec.c
  widgets/textedit/prime_textedit.c)
target_include_directories(prime_platform PUBLIC
  platform
  platform/common
  widgets/font
  widgets/ime
  widgets/markdown
  widgets/textedit)
target_compile_definitions(prime_platform PUBLIC PRIME_UNIFONT_LVGL)
target_link_libraries(prime_platform PUBLIC prime prime_protocol prime_md lvgl freetype)
prime_warnings(prime_platform)

if(PRIME_UEFI)
  target_sources(prime_platform PRIVATE
    platform/uefi/uefi_platform.c
    platform/uefi/uefi_key_translate.c)
  target_link_libraries(prime_platform PUBLIC prime_uefi_base prime_libc prime_efi_headers)
else()
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
  if(NOT EXISTS "${PRIME_SDL_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "SDL3 sources not found in ${PRIME_SDL_DIR} (set PRIME_SDL_DIR)")
  endif()
  add_subdirectory("${PRIME_SDL_DIR}" sdl EXCLUDE_FROM_ALL SYSTEM)

  target_sources(prime_platform PRIVATE
    platform/sdl/sdl_platform.c
    platform/sdl/sdl_key_translate.c)
  target_include_directories(prime_platform PRIVATE platform/sdl)
  target_link_libraries(prime_platform PUBLIC SDL3::SDL3-static)
endif()
endif() # PRIME_APPS

# ----------------------------------------------------------- data files

if(PRIME_BUILD_DATA)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(_uf "${PRIME_UNIFONT_DIR}/font/precompiled")
set(_uf_v "${PRIME_UNIFONT_VERSION}")
set(_uf_base "${_uf}/unifont-${_uf_v}.hex")
set(_uf_upper "${_uf}/unifont_upper-${_uf_v}.hex")
set(_uf_jp "${_uf}/unifont_jp-${_uf_v}.hex")
set(_uf_comb "${_uf}/unifont-combining-${_uf_v}.txt")
set(_fontgen "${CMAKE_SOURCE_DIR}/tools/fontgen/fontgen.py")
set(_uf_info "GNU Unifont ${_uf_v}, converted by PRIME fontgen. License: SIL Open Font License 1.1 (licenses/Unifont-OFL-1.1.txt).")

add_custom_command(
  OUTPUT "${PRIME_ASSET_DIR}/fonts/unifont.bin"
  COMMAND Python3::Interpreter -I "${_fontgen}" -o "${PRIME_ASSET_DIR}/fonts/unifont.bin"
          "${_uf_base}" "${_uf_upper}" --combining "${_uf_comb}"
          --info "${_uf_info} Variant: unifont + unifont_upper."
  DEPENDS "${_fontgen}" "${_uf_base}" "${_uf_upper}" "${_uf_comb}"
  COMMENT "fontgen: unifont.bin"
  VERBATIM)
add_custom_command(
  OUTPUT "${PRIME_ASSET_DIR}/fonts/unifont_jp.bin"
  COMMAND Python3::Interpreter -I "${_fontgen}" -o "${PRIME_ASSET_DIR}/fonts/unifont_jp.bin"
          "${_uf_upper}" "${_uf_jp}" --combining "${_uf_comb}"
          --info "${_uf_info} Variant: unifont_jp + unifont_upper."
  DEPENDS "${_fontgen}" "${_uf_jp}" "${_uf_upper}" "${_uf_comb}"
  COMMENT "fontgen: unifont_jp.bin"
  VERBATIM)

# Dictionaries: upstream data -> dictgen (Python) -> .tsv -> dicttool -> .dict
set(_dictgen "${CMAKE_SOURCE_DIR}/tools/dictgen/dictgen.py")
set(_dict_outputs)
set(_dict_stage_files)
if(EXISTS "${PRIME_RIME_WUBI_DIR}/wubi86.dict.yaml")
  set(_tsv "${CMAKE_BINARY_DIR}/dictgen/wubi86.tsv")
  add_custom_command(
    OUTPUT "${_tsv}"
    COMMAND Python3::Interpreter -I "${_dictgen}" rime-table
            "${PRIME_RIME_WUBI_DIR}/wubi86.dict.yaml" -o "${_tsv}"
            --source rime-wubi --license LGPL-3.0-only
    DEPENDS "${_dictgen}" "${PRIME_RIME_WUBI_DIR}/wubi86.dict.yaml"
    COMMENT "dictgen: wubi86.tsv"
    VERBATIM)
  add_custom_command(
    OUTPUT "${PRIME_ASSET_DIR}/dict/wubi86.dict"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_ASSET_DIR}/dict"
    COMMAND "${PRIME_DICTTOOL}" build -k table -o "${PRIME_ASSET_DIR}/dict/wubi86.dict" "${_tsv}"
    DEPENDS "${_tsv}" ${PRIME_DICTTOOL_DEP}
    COMMENT "dicttool: wubi86.dict"
    VERBATIM)
  list(APPEND _dict_outputs "${PRIME_ASSET_DIR}/dict/wubi86.dict")
  list(APPEND _dict_stage_files
    "methods/wubi86.ini|${CMAKE_SOURCE_DIR}/methods/wubi/wubi86.ini"
    "licenses/rime-wubi-LGPL-3.0.txt|${PRIME_RIME_WUBI_DIR}/LICENSE")
else()
  message(WARNING "rime-wubi not found in ${PRIME_RIME_WUBI_DIR}: wubi86 is not built")
endif()

# Pinyin (plan.md §3.2): luna_pinyin readings + essay vocabulary, converted
# to Simplified Chinese with OpenCC t2s (see tools/dictgen/dictgen.py).
set(_luna "${PRIME_RIME_LUNA_DIR}/luna_pinyin.dict.yaml")
set(_t2s "${PRIME_OPENCC_DIR}/data/dictionary")
if(PRIME_PINYIN_VOCABULARY STREQUAL "essay-simp")
  set(_essay "${PRIME_RIME_ESSAY_SIMP_DIR}/essay-zh-hans.txt")
  set(_essay_args --vocabulary-simplified --vocabulary-source rime-essay-simp)
  set(_essay_license "${PRIME_RIME_ESSAY_SIMP_DIR}/LICENSE")
else()
  set(_essay "${PRIME_RIME_ESSAY_DIR}/essay.txt")
  set(_essay_args --vocabulary-source rime-essay)
  set(_essay_license "${PRIME_RIME_ESSAY_DIR}/LICENSE")
endif()
if(EXISTS "${_luna}" AND EXISTS "${_essay}" AND EXISTS "${_t2s}/TSCharacters.txt")
  # Older OpenCC trees omit this optional input. Track its addition/removal too.
  file(GLOB _normalization_table CONFIGURE_DEPENDS "${_t2s}/CJK_Compatibility_Ideographs.txt")
  set(_normalization_inputs "${CMAKE_BINARY_DIR}/dictgen/normalization-inputs.txt")
  file(GENERATE OUTPUT "${_normalization_inputs}" CONTENT "${_normalization_table}\n")
  set(_tsv "${CMAKE_BINARY_DIR}/dictgen/pinyin.tsv")
  add_custom_command(
    OUTPUT "${_tsv}"
    COMMAND Python3::Interpreter -I "${_dictgen}" rime-pinyin "${_luna}"
            --vocabulary "${_essay}" ${_essay_args} --opencc "${_t2s}" -o "${_tsv}"
            --name pinyin --source rime-luna-pinyin --license LGPL-3.0-only
    DEPENDS "${_dictgen}" "${_luna}" "${_essay}" "${_t2s}/TSCharacters.txt"
            "${_t2s}/TSPhrases.txt" "${_normalization_inputs}" ${_normalization_table}
    COMMENT "dictgen: pinyin.tsv"
    VERBATIM)
  add_custom_command(
    OUTPUT "${PRIME_ASSET_DIR}/dict/pinyin.dict"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_ASSET_DIR}/dict"
    COMMAND "${PRIME_DICTTOOL}" build -k phonetic -o "${PRIME_ASSET_DIR}/dict/pinyin.dict" "${_tsv}"
    DEPENDS "${_tsv}" ${PRIME_DICTTOOL_DEP}
    COMMENT "dicttool: pinyin.dict"
    VERBATIM)
  list(APPEND _dict_outputs "${PRIME_ASSET_DIR}/dict/pinyin.dict")
  list(APPEND _dict_stage_files
    "methods/pinyin.ini|${CMAKE_SOURCE_DIR}/methods/pinyin/pinyin.ini"
    "licenses/rime-luna-pinyin-LGPL-3.0.txt|${PRIME_RIME_LUNA_DIR}/LICENSE"
    "licenses/${PRIME_PINYIN_VOCABULARY}-LGPL-3.0.txt|${_essay_license}"
    "licenses/OpenCC-Apache-2.0.txt|${PRIME_OPENCC_DIR}/LICENSE")
  file(GLOB _double_pinyin CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/methods/shuangpin/*.ini")
  foreach(_ini IN LISTS _double_pinyin)
    get_filename_component(_name "${_ini}" NAME)
    list(APPEND _dict_stage_files "methods/${_name}|${_ini}")
  endforeach()
  set(PRIME_HAVE_PINYIN ON)
else()
  message(WARNING "rime-luna-pinyin, ${PRIME_PINYIN_VOCABULARY} or OpenCC not found: pinyin is not built")
  set(PRIME_HAVE_PINYIN OFF)
endif()

if(PRIME_HAVE_PINYIN AND EXISTS "${PRIME_RIME_WUBI_DIR}/wubi86.dict.yaml")
  list(APPEND _dict_stage_files
    "methods/wubi_pinyin.ini|${CMAKE_SOURCE_DIR}/methods/mixed/wubi_pinyin.ini")
endif()

include(cmake/japanese.cmake)
include(cmake/traditional.cmake)

set(_stage_files
  ${_dict_stage_files}
  "methods/hangul2.ini|${CMAKE_SOURCE_DIR}/methods/hangul/hangul2.ini"
  "prime.ini|${CMAKE_SOURCE_DIR}/data/prime.ini"
  "notepad.ini|${CMAKE_SOURCE_DIR}/data/notepad.ini"
  "layouts/ansi.ini|${CMAKE_SOURCE_DIR}/data/layouts/ansi.ini"
  "layouts/jis109.ini|${CMAKE_SOURCE_DIR}/data/layouts/jis109.ini"
  "layouts/de.ini|${CMAKE_SOURCE_DIR}/data/layouts/de.ini"
  "layouts/fr.ini|${CMAKE_SOURCE_DIR}/data/layouts/fr.ini"
  "layouts/uk.ini|${CMAKE_SOURCE_DIR}/data/layouts/uk.ini"
  "licenses/PRIME-MPL-2.0.txt|${CMAKE_SOURCE_DIR}/LICENSES/MPL-2.0.txt"
  "licenses/PRIME-BSD-2-Clause.txt|${CMAKE_SOURCE_DIR}/LICENSES/BSD-2-Clause.txt"
  "licenses/Unifont-OFL-1.1.txt|${PRIME_UNIFONT_DIR}/OFL-1.1.txt"
  "licenses/LVGL-MIT.txt|${PRIME_LVGL_DIR}/LICENCE.txt")
if(PRIME_APPS)
  list(APPEND _stage_files
    "licenses/MD4C-MIT.txt|${PRIME_MD4C_DIR}/LICENSE.md"
    "licenses/FreeType-FTL.txt|${PRIME_FREETYPE_DIR}/docs/FTL.TXT")
endif()
# Outline font for regional glyph shapes (plan.md §9.2), when fetched
# (scripts/fetch-deps.ps1 -NotoCJK); prime.ini falls back to Unifont.
if(PRIME_APPS AND EXISTS "${PRIME_NOTO_CJK_FONT}")
  list(APPEND _stage_files
    "fonts/NotoSansCJK.ttc|${PRIME_NOTO_CJK_FONT}"
    "licenses/NotoSansCJK-OFL-1.1.txt|${PRIME_REF_DIR}/NotoSansCJK-LICENSE.txt")
else()
  message(STATUS "Noto Sans CJK: not staged (${PRIME_NOTO_CJK_FONT})")
endif()
if(PRIME_DESKTOP)
  list(APPEND _stage_files "licenses/SDL-zlib.txt|${PRIME_SDL_DIR}/LICENSE.txt")
endif()
# Linked into the x86 / x64 PrimeTsf.dll (platform/tsf/CMakeLists.txt).
if(PRIME_WINDOWS_IME)
  list(APPEND _stage_files "licenses/YY-Thunks-MIT.txt|${PRIME_YY_THUNKS_DIR}/LICENSE")
endif()
# Methods sharing upstream data list the same license file.
list(REMOVE_DUPLICATES _stage_files)

set(_stage_outputs "${PRIME_ASSET_DIR}/fonts/unifont.bin" "${PRIME_ASSET_DIR}/fonts/unifont_jp.bin"
  ${_dict_outputs})
if(PRIME_UEFI)
  # Retire just the opposite representation of these generated resources
  # when reconfiguring a build or deploying over an older ESP.
  set(_assets ${_stage_outputs})
  set(_stage_outputs)
  set(_obsolete)
  if(PRIME_COMPRESS_ASSETS)
    list(APPEND _stage_files "licenses/Zstd-BSD-3-Clause.txt|${PRIME_ZSTD_DIR}/LICENSE")
  endif()
  foreach(_raw IN LISTS _assets)
    file(RELATIVE_PATH _rel "${PRIME_ASSET_DIR}" "${_raw}")
    if(PRIME_COMPRESS_ASSETS)
      set(_dst "${PRIME_STAGE_DIR}/${_rel}.zst")
      get_filename_component(_dir "${_dst}" DIRECTORY)
      add_custom_command(OUTPUT "${_dst}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_dir}"
        COMMAND "${PRIME_PACK}" "${_raw}" "${_dst}"
        DEPENDS "${_raw}" dicttool_host "${PRIME_PACK}" VERBATIM)
      list(APPEND _stage_outputs "${_dst}")
      list(APPEND _obsolete "${_rel}")
    else()
      list(APPEND _stage_outputs "${_raw}")
      list(APPEND _obsolete "${_rel}.zst")
    endif()
  endforeach()
  if(NOT PRIME_COMPRESS_ASSETS)
    list(APPEND _obsolete "licenses/Zstd-BSD-3-Clause.txt")
  endif()
  set(_stage_old ${_obsolete})
  list(TRANSFORM _stage_old PREPEND "${PRIME_STAGE_DIR}/")
  list(TRANSFORM _obsolete PREPEND "${PRIME_DEPLOY_DIR}/EFI/PRIME/")
  set(_cleanup COMMAND ${CMAKE_COMMAND} -E rm -f ${_stage_old})
endif()
foreach(_entry IN LISTS _stage_files)
  string(REPLACE "|" ";" _pair "${_entry}")
  list(GET _pair 0 _dst)
  list(GET _pair 1 _src)
  add_custom_command(
    OUTPUT "${PRIME_STAGE_DIR}/${_dst}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_src}" "${PRIME_STAGE_DIR}/${_dst}"
    DEPENDS "${_src}"
    VERBATIM)
  list(APPEND _stage_outputs "${PRIME_STAGE_DIR}/${_dst}")
endforeach()
add_custom_target(prime_data ALL ${_cleanup} DEPENDS ${_stage_outputs})
endif() # PRIME_BUILD_DATA

# ---------------------------------------------------------- applications

# prime_add_app(<target> <EFI image name> sources...)
function(prime_add_app target efi_name)
  add_executable(${target} ${ARGN})
  target_link_libraries(${target} PRIVATE prime_platform)
  prime_warnings(${target})
  set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PRIME_STAGE_DIR}")
  if(PRIME_UEFI)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${efi_name}" SUFFIX ".efi")
  endif()
  add_dependencies(${target} prime_data)
endfunction()

if(PRIME_APPS)
prime_add_app(keyinspect KeyInspector apps/keyinspect/keyinspect.c)
prime_add_app(notepad Notepad apps/notepad/notepad.c)
target_sources(notepad PRIVATE apps/notepad/display.c)
endif()

if(PRIME_UEFI)
  # PrimeDxe.efi: EFI_PRIME_PROTOCOL as a boot service driver (plan.md §6).
  add_executable(prime_dxe protocol/driver.c)
  target_link_libraries(prime_dxe PRIVATE prime_protocol prime_uefi_base prime_libc)
  # The toolchain links applications; the later /subsystem wins.
  target_link_options(prime_dxe PRIVATE "-Wl,/subsystem:efi_boot_service_driver")
  prime_warnings(prime_dxe)
  set_target_properties(prime_dxe PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PRIME_STAGE_DIR}"
    OUTPUT_NAME PrimeDxe SUFFIX ".efi")
  add_dependencies(prime_dxe prime_data)

  # PrimeTest.efi: protocol, unload and learning checks in firmware (text only).
  add_executable(prime_test apps/primetest/primetest.c widgets/font/prime_unifont.c)
  target_include_directories(prime_test PRIVATE widgets/font)
  target_link_libraries(prime_test PRIVATE prime_protocol prime_uefi_base prime_libc)
  prime_warnings(prime_test)
  set_target_properties(prime_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PRIME_STAGE_DIR}"
    OUTPUT_NAME PrimeTest SUFFIX ".efi")

  # Copy the staging directory to <ESP>/EFI/PRIME (default: qemu/uefi).
  add_custom_target(deploy
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_DEPLOY_DIR}/EFI/PRIME"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PRIME_STAGE_DIR}" "${PRIME_DEPLOY_DIR}/EFI/PRIME"
    COMMAND ${CMAKE_COMMAND} -E rm -f ${_obsolete}
    DEPENDS keyinspect notepad prime_dxe prime_test prime_data
    COMMENT "Deploying to ${PRIME_DEPLOY_DIR}/EFI/PRIME"
    VERBATIM)
  install(DIRECTORY "${PRIME_STAGE_DIR}/" DESTINATION "EFI/PRIME")
endif()

# ------------------------------------------------------ Windows TSF IME

if(PRIME_WINDOWS_IME)
  set(PRIME_TSF_OUTPUT_DIR "${PRIME_STAGE_DIR}")
  add_subdirectory(platform/tsf)
endif()

# ----------------------------------------------------------------- tests

if(PRIME_DESKTOP)
  enable_testing()

  # The UEFI libc shim, compiled for the host with every symbol renamed
  # (tests/libc_rename.h) so it can be tested next to the host C library.
  add_library(prime_libc_host OBJECT
    libc/src/printf.c
    libc/src/stdlib.c
    libc/src/string.c)
  target_compile_options(prime_libc_host PRIVATE
    -ffreestanding -fno-builtin -nostdlibinc
    -include "${CMAKE_SOURCE_DIR}/tests/libc_rename.h")
  target_include_directories(prime_libc_host BEFORE PRIVATE libc/include)

  add_executable(test_core
    tests/test_core.c
    tests/test_ime.c
    tests/test_protocol.c
    tests/test_markdown.c
    tests/test_textbuf.c
    tests/textbuf_alloc.c
    widgets/textedit/prime_textcodec.c
    platform/uefi/uefi_key_translate.c
    platform/win32/win32_input_mode.c
    platform/win32/win32_key_translate.c
    platform/win32/win32_setup.c
    platform/win32/win32_utf16.c
    $<TARGET_OBJECTS:prime_libc_host>)
  target_include_directories(test_core PRIVATE platform/uefi platform/win32 widgets/font
    widgets/textedit core)
  target_compile_definitions(test_core PRIVATE
    PRIME_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    PRIME_STAGE_DIR="${PRIME_STAGE_DIR}")
  include(cmake/zstd.cmake)
  target_sources(test_core PRIVATE widgets/font/prime_unifont.c tests/test_unpack.c
    platform/common/prime_unpack.c)
  target_include_directories(test_core PRIVATE platform/common)
  target_link_libraries(test_core PRIVATE prime_zstd)
  target_link_libraries(test_core PRIVATE prime prime_protocol prime_dictbuild prime_md)
  # setjmp/longjmp use the MS x64 ABI, which a Windows x64 host shares.
  if(WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
    target_sources(test_core PRIVATE libc/src/setjmp.c)
    set_source_files_properties(libc/src/setjmp.c PROPERTIES
      INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/libc/include")
    target_compile_definitions(test_core PRIVATE PRIME_TEST_SETJMP)
  endif()
  prime_warnings(test_core)
  add_dependencies(test_core prime_data)
  add_test(NAME core COMMAND test_core)

  if(WIN32 AND TARGET prime_tsf)
    add_executable(test_tsf_mode platform/tsf/test_input_mode.cpp)
    add_executable(test_tsf_learning platform/tsf/test_learning.cpp)
    add_executable(test_tsf_uiless platform/tsf/test_uiless.cpp)
    foreach(_test IN ITEMS test_tsf_mode test_tsf_learning test_tsf_uiless)
      target_compile_features(${_test} PRIVATE cxx_std_17)
      target_compile_options(${_test} PRIVATE -fno-exceptions -fno-rtti)
      target_link_libraries(${_test} PRIVATE prime ole32 oleaut32 uuid user32 advapi32)
      add_dependencies(${_test} prime_tsf prime_data)
      prime_warnings(${_test})
    endforeach()
    add_test(NAME tsf_input_mode COMMAND test_tsf_mode "$<TARGET_FILE:prime_tsf>")
    add_test(NAME tsf_uiless COMMAND test_tsf_uiless "$<TARGET_FILE:prime_tsf>")
    if(TARGET Python3::Interpreter)
      add_test(NAME tsf_learning
        COMMAND Python3::Interpreter -I "${CMAKE_SOURCE_DIR}/tests/test_tsf_learning.py"
          "$<TARGET_FILE:test_tsf_learning>" "$<TARGET_FILE:prime_tsf>")
      set_tests_properties(tsf_learning PROPERTIES TIMEOUT 45 SKIP_RETURN_CODE 77)
      if(PRIME_HAVE_PINYIN AND EXISTS "${PRIME_RIME_WUBI_DIR}/wubi86.dict.yaml")
        add_test(NAME tsf_methods
          COMMAND Python3::Interpreter -I "${CMAKE_SOURCE_DIR}/tests/test_tsf_methods.py"
            "$<TARGET_FILE:test_tsf_learning>" "$<TARGET_FILE:prime_tsf>")
        set_tests_properties(tsf_methods PROPERTIES TIMEOUT 45)
      endif()
    endif()
  endif()

  if(WIN32 AND TARGET prime_setup AND TARGET Python3::Interpreter)
    add_test(NAME setup_parent_conflict
      COMMAND Python3::Interpreter -I "${CMAKE_SOURCE_DIR}/tests/test_setup.py" "$<TARGET_FILE:prime_setup>")
    add_test(NAME setup_gui
      COMMAND Python3::Interpreter -I "${CMAKE_SOURCE_DIR}/tests/test_setup_gui.py" "$<TARGET_FILE:prime_setup>")
    set_tests_properties(setup_gui PROPERTIES TIMEOUT 60)
    if(TARGET test_tsf_uiless AND PRIME_HAVE_JAPANESE)
      add_test(NAME setup_selection
        COMMAND Python3::Interpreter -I "${CMAKE_SOURCE_DIR}/tests/test_setup.py"
          "$<TARGET_FILE:prime_setup>" "$<TARGET_FILE:test_tsf_uiless>" "$<TARGET_FILE:test_tsf_mode>")
    endif()
  endif()

  # Key sequence -> conversion result (plan.md §11, M1).
  add_executable(prime_harness tests/harness/harness.c)
  target_link_libraries(prime_harness PRIVATE prime)
  prime_warnings(prime_harness)
  set_target_properties(prime_harness PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  add_dependencies(prime_harness prime_data)
  if(PRIME_HAVE_JAPANESE)
    target_include_directories(prime_harness PRIVATE "${_jp}")
    target_compile_definitions(prime_harness PRIVATE PRIME_MOZC_ORACLE)
    add_test(NAME japanese_grammar COMMAND prime_harness --check-mozc
             "${PRIME_STAGE_DIR}/dict/japanese.dict" "${_jp}/mozc-penalties")
    add_test(NAME harness_japanese COMMAND prime_harness --data "${PRIME_STAGE_DIR}" --method japanese
             --cases "${CMAKE_SOURCE_DIR}/tests/harness/japanese.txt")
    add_custom_target(japanese_eval
      COMMAND prime_harness --check-mozc "${PRIME_STAGE_DIR}/dict/japanese.dict" "${_jp}/mozc-penalties"
      COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/tests/harness/japanese_eval.py"
        "${_oss}/evaluation.tsv" "$<TARGET_FILE:prime_harness>" "${PRIME_STAGE_DIR}" "${_jp}/evaluation"
        "${_jp}/reference.dict" "${PRIME_STAGE_DIR}/dict/japanese.dict" "${PRIME_STAGE_DIR}/dict/japanese-lite.dict"
      DEPENDS prime_harness japanese_reference VERBATIM)
  endif()
  if(EXISTS "${PRIME_RIME_WUBI_DIR}/wubi86.dict.yaml")
    add_test(NAME harness_wubi86
      COMMAND prime_harness --data "${PRIME_STAGE_DIR}" --method wubi86
              --cases "${CMAKE_SOURCE_DIR}/tests/harness/wubi86.txt")
  endif()
  add_test(NAME harness_hangul2
    COMMAND prime_harness --data "${PRIME_STAGE_DIR}" --method hangul2
            --cases "${CMAKE_SOURCE_DIR}/tests/harness/hangul2.txt")
  foreach(_m cangjie5 quick5 jyutping bopomofo)
    string(TOUPPER "${_m}" _M)
    string(REGEX REPLACE "[0-9]+$" "" _M "${_M}")
    if(PRIME_HAVE_${_M})
      add_test(NAME harness_${_m}
        COMMAND prime_harness --data "${PRIME_STAGE_DIR}" --method ${_m}
                --cases "${CMAKE_SOURCE_DIR}/tests/harness/${_m}.txt")
    endif()
  endforeach()
  if(PRIME_HAVE_PINYIN AND EXISTS "${PRIME_RIME_WUBI_DIR}/wubi86.dict.yaml")
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/notepad-test")
    add_executable(test_notepad tests/test_notepad.c tests/textbuf_alloc.c)
    target_link_libraries(test_notepad PRIVATE prime_platform SDL3::SDL3-static)
    target_compile_definitions(test_notepad PRIVATE PRIME_TEST_DIR="${CMAKE_BINARY_DIR}/notepad-test")
    prime_warnings(test_notepad)
    add_dependencies(test_notepad prime_data)
    add_test(NAME notepad COMMAND test_notepad --data "${PRIME_STAGE_DIR}")
    set_tests_properties(notepad PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=dummy" TIMEOUT 30)
  endif()

  # Outline fonts: block cache, face list, FreeType fonts, font sets.
  add_executable(test_font tests/test_font.c)
  target_link_libraries(test_font PRIVATE prime_platform SDL3::SDL3-static)
  target_compile_definitions(test_font PRIVATE
    PRIME_TEST_TTF="${PRIME_LVGL_DIR}/src/libs/freetype/LiberationSans-Regular.ttf")
  prime_warnings(test_font)
  add_dependencies(test_font prime_data)
  add_test(NAME font COMMAND test_font --data "${PRIME_STAGE_DIR}")
  set_tests_properties(font PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=dummy" TIMEOUT 60)

  if(PRIME_HAVE_PINYIN AND CMAKE_GENERATOR STREQUAL "Ninja" AND
     EXISTS "${_t2s}/CJK_Compatibility_Ideographs.txt")
    add_test(NAME pinyin_normalization_dependency
      COMMAND "${CMAKE_MAKE_PROGRAM}" -t query dictgen/pinyin.tsv)
    set_tests_properties(pinyin_normalization_dependency PROPERTIES
      PASS_REGULAR_EXPRESSION "CJK_Compatibility_Ideographs[.]txt")
  endif()

  if(PRIME_HAVE_PINYIN AND EXISTS "${PRIME_RIME_WUBI_DIR}/wubi86.dict.yaml")
    add_test(NAME harness_wubi_pinyin
      COMMAND prime_harness --data "${PRIME_STAGE_DIR}" --method wubi_pinyin
              --cases "${CMAKE_SOURCE_DIR}/tests/harness/wubi_pinyin.txt")
    add_test(NAME mixed_eval
      COMMAND Python3::Interpreter -I "${CMAKE_SOURCE_DIR}/tests/harness/mixed_eval.py"
              "$<TARGET_FILE:prime_harness>" "${PRIME_STAGE_DIR}" "${CMAKE_BINARY_DIR}/dictgen")
  endif()
  if(PRIME_HAVE_PINYIN)
    add_test(NAME shuangpin_eval
      COMMAND Python3::Interpreter -I "${CMAKE_SOURCE_DIR}/tests/harness/shuangpin_eval.py"
              "$<TARGET_FILE:prime_harness>" "${PRIME_DICTTOOL}" "${PRIME_STAGE_DIR}"
              "${CMAKE_BINARY_DIR}/dictgen/pinyin.tsv")
    foreach(_m flypy mspy)
      add_test(NAME harness_${_m}
        COMMAND prime_harness --data "${PRIME_STAGE_DIR}" --method ${_m}
                --cases "${CMAKE_SOURCE_DIR}/tests/harness/${_m}.txt")
    endforeach()
    add_test(NAME harness_pinyin
      COMMAND prime_harness --data "${PRIME_STAGE_DIR}" --method pinyin
              --cases "${CMAKE_SOURCE_DIR}/tests/harness/pinyin.txt")
  endif()
endif()
