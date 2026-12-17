# SPDX-License-Identifier: MPL-2.0
# Shared by the firmware decoder, its host tests and the native packer.
set(_z "${PRIME_ZSTD_DIR}/lib")
if(NOT EXISTS "${_z}/zstd.h")
  message(FATAL_ERROR "Zstd sources not found in ${PRIME_ZSTD_DIR} (git submodule update --init)")
endif()
add_library(prime_zstd STATIC
  "${_z}/common/debug.c"
  "${_z}/common/entropy_common.c"
  "${_z}/common/error_private.c"
  "${_z}/common/fse_decompress.c"
  "${_z}/common/xxhash.c"
  "${_z}/common/zstd_common.c"
  "${_z}/decompress/huf_decompress.c"
  "${_z}/decompress/zstd_ddict.c"
  "${_z}/decompress/zstd_decompress.c"
  "${_z}/decompress/zstd_decompress_block.c")
target_include_directories(prime_zstd SYSTEM PUBLIC "${_z}")
target_compile_definitions(prime_zstd PRIVATE ZSTD_DISABLE_ASM=1 ZSTD_LEGACY_SUPPORT=0)
if(PRIME_UEFI)
  target_link_libraries(prime_zstd PRIVATE prime_libc)
  target_compile_definitions(prime_zstd PRIVATE ZSTD_NO_INTRINSICS DYNAMIC_BMI2=0)
  target_compile_options(prime_zstd PRIVATE -include "${CMAKE_SOURCE_DIR}/platform/uefi/zstd_compat.h")
else()
  file(GLOB _compress CONFIGURE_DEPENDS "${_z}/compress/*.c")
  target_sources(prime_zstd PRIVATE ${_compress})
endif()
