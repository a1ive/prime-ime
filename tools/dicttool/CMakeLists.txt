# SPDX-License-Identifier: MPL-2.0
#
# dicttool: host tool that builds *.dict files (plan.md §5.2). It shares
# the format header and the reader (core/dictionary.c, core/trie.c) with
# the runtime.
#
# Used directly by the desktop build (add_subdirectory) and as a separate
# host project by the UEFI builds (ExternalProject, see the top level
# CMakeLists.txt).

cmake_minimum_required(VERSION 3.21)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(prime_dicttool LANGUAGES C)
  set(CMAKE_C_STANDARD 11)
  set(CMAKE_C_STANDARD_REQUIRED ON)
  if(WIN32)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  endif()
endif()

get_filename_component(_prime_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

add_library(prime_dictbuild STATIC dictbuild.c)
target_include_directories(prime_dictbuild PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
if(TARGET prime)
  # Desktop build: link the host libprime.
  target_link_libraries(prime_dictbuild PUBLIC prime)
else()
  target_sources(prime_dictbuild PRIVATE
    "${_prime_root}/core/dictionary.c"
    "${_prime_root}/core/trie.c"
    "${_prime_root}/core/utf8.c")
  target_include_directories(prime_dictbuild PUBLIC "${_prime_root}/include")
endif()
target_compile_options(prime_dictbuild PRIVATE -Wall -Wextra -Wno-unused-parameter)

add_executable(dicttool dicttool.c)
target_link_libraries(dicttool PRIVATE prime_dictbuild)
target_compile_options(dicttool PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  install(TARGETS dicttool RUNTIME DESTINATION bin)
  if(PRIME_COMPRESS_ASSETS)
    include("${_prime_root}/cmake/zstd.cmake")
    add_executable(prime_pack pack.c)
    target_link_libraries(prime_pack PRIVATE prime_zstd)
    target_compile_options(prime_pack PRIVATE -Wall -Wextra)
  endif()
endif()
