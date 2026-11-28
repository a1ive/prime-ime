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
else()
  set(PRIME_UEFI OFF)
  set(PRIME_PLATFORM sdl)
  if(WIN32)
    # fopen/sscanf "deprecation" warnings of the Microsoft CRT.
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  endif()
endif()

set(PRIME_REF_DIR "${CMAKE_SOURCE_DIR}/ref" CACHE PATH "Directory with the upstream checkouts (plan.md 5.1)")
set(PRIME_LVGL_DIR "${PRIME_REF_DIR}/lvgl" CACHE PATH "LVGL source tree")
set(PRIME_EDK2_DIR "${PRIME_REF_DIR}/edk2-stable202611" CACHE PATH "EDK2 tree (only MdePkg/Include is used)")
set(PRIME_SDL_DIR "${PRIME_REF_DIR}/SDL" CACHE PATH "SDL3 source tree")
set(PRIME_UNIFONT_DIR "${PRIME_REF_DIR}/unifont-18.0.01" CACHE PATH "GNU Unifont source release")
set(PRIME_UNIFONT_VERSION "18.0.01" CACHE STRING "GNU Unifont version")
set(PRIME_DEPLOY_DIR "${CMAKE_SOURCE_DIR}/qemu/uefi" CACHE PATH "ESP root used by the 'deploy' target (UEFI builds)")

set(PRIME_STAGE_DIR "${CMAKE_BINARY_DIR}/stage")

function(prime_warnings target)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter
    -Wno-missing-field-initializers)
endfunction()

# ---------------------------------------------------------------- UEFI base

if(PRIME_UEFI)
  if(PRIME_UEFI_ARCH STREQUAL "x64")
    set(_edk2_arch X64)
    set(PRIME_EFI_ARCH_SUFFIX X64)
  else()
    set(_edk2_arch AArch64)
    set(PRIME_EFI_ARCH_SUFFIX AA64)
  endif()
  if(NOT EXISTS "${PRIME_EDK2_DIR}/MdePkg/Include/Uefi.h")
    message(FATAL_ERROR "EDK2 headers not found in ${PRIME_EDK2_DIR} (set PRIME_EDK2_DIR)")
  endif()

  add_library(prime_efi_headers INTERFACE)
  target_include_directories(prime_efi_headers SYSTEM INTERFACE
    "${PRIME_EDK2_DIR}/MdePkg/Include"
    "${PRIME_EDK2_DIR}/MdePkg/Include/${_edk2_arch}"
    "${CMAKE_SOURCE_DIR}/platform/uefi")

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
  core/ini.c
  core/keymap.c
  core/utf8.c)
target_include_directories(prime PUBLIC include)
prime_warnings(prime)

# ----------------------------------------------------------------- LVGL

include(cmake/lvgl.cmake)

# ------------------------------------------------------------- platform

add_library(prime_platform STATIC
  platform/common/prime_common.c
  platform/common/prime_indev.c
  widgets/font/prime_unifont.c)
target_include_directories(prime_platform PUBLIC
  platform
  platform/common
  widgets/font)
target_compile_definitions(prime_platform PUBLIC PRIME_UNIFONT_LVGL)
target_link_libraries(prime_platform PUBLIC prime lvgl)
prime_warnings(prime_platform)

if(PRIME_UEFI)
  target_sources(prime_platform PRIVATE
    platform/uefi/uefi_platform.c
    platform/uefi/uefi_key_translate.c)
  target_link_libraries(prime_platform PUBLIC prime_libc prime_efi_headers)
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

# ----------------------------------------------------------- data files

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
  OUTPUT "${PRIME_STAGE_DIR}/fonts/unifont.bin"
  COMMAND Python3::Interpreter -I "${_fontgen}" -o "${PRIME_STAGE_DIR}/fonts/unifont.bin"
          "${_uf_base}" "${_uf_upper}" --combining "${_uf_comb}"
          --info "${_uf_info} Variant: unifont + unifont_upper."
  DEPENDS "${_fontgen}" "${_uf_base}" "${_uf_upper}" "${_uf_comb}"
  COMMENT "fontgen: unifont.bin"
  VERBATIM)
add_custom_command(
  OUTPUT "${PRIME_STAGE_DIR}/fonts/unifont_jp.bin"
  COMMAND Python3::Interpreter -I "${_fontgen}" -o "${PRIME_STAGE_DIR}/fonts/unifont_jp.bin"
          "${_uf_upper}" "${_uf_jp}" --combining "${_uf_comb}"
          --info "${_uf_info} Variant: unifont_jp + unifont_upper."
  DEPENDS "${_fontgen}" "${_uf_jp}" "${_uf_upper}" "${_uf_comb}"
  COMMENT "fontgen: unifont_jp.bin"
  VERBATIM)

set(_stage_files
  "prime.ini|${CMAKE_SOURCE_DIR}/data/prime.ini"
  "layouts/ansi.ini|${CMAKE_SOURCE_DIR}/data/layouts/ansi.ini"
  "layouts/jis109.ini|${CMAKE_SOURCE_DIR}/data/layouts/jis109.ini"
  "licenses/Unifont-OFL-1.1.txt|${PRIME_UNIFONT_DIR}/OFL-1.1.txt"
  "licenses/LVGL-MIT.txt|${PRIME_LVGL_DIR}/LICENCE.txt")
if(NOT PRIME_UEFI)
  list(APPEND _stage_files "licenses/SDL-zlib.txt|${PRIME_SDL_DIR}/LICENSE.txt")
endif()

set(_stage_outputs "${PRIME_STAGE_DIR}/fonts/unifont.bin" "${PRIME_STAGE_DIR}/fonts/unifont_jp.bin")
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
add_custom_target(prime_data ALL DEPENDS ${_stage_outputs})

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

prime_add_app(keyinspect KeyInspector apps/keyinspect/keyinspect.c)

if(PRIME_UEFI)
  # Copy the staging directory to <ESP>/EFI/PRIME (default: qemu/uefi).
  add_custom_target(deploy
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_DEPLOY_DIR}/EFI/PRIME"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PRIME_STAGE_DIR}" "${PRIME_DEPLOY_DIR}/EFI/PRIME"
    DEPENDS keyinspect prime_data
    COMMENT "Deploying to ${PRIME_DEPLOY_DIR}/EFI/PRIME"
    VERBATIM)
  install(DIRECTORY "${PRIME_STAGE_DIR}/" DESTINATION "EFI/PRIME")
endif()

# ----------------------------------------------------------------- tests

if(NOT PRIME_UEFI)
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
    platform/uefi/uefi_key_translate.c
    $<TARGET_OBJECTS:prime_libc_host>)
  target_include_directories(test_core PRIVATE platform/uefi widgets/font)
  target_compile_definitions(test_core PRIVATE
    PRIME_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    PRIME_STAGE_DIR="${PRIME_STAGE_DIR}")
  target_sources(test_core PRIVATE widgets/font/prime_unifont.c)
  target_link_libraries(test_core PRIVATE prime)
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
endif()
