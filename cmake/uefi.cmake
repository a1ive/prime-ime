# SPDX-License-Identifier: MPL-2.0
#
# Common UEFI cross toolchain (clang + lld-link, PE/COFF). Included by
# toolchain-uefi-x64.cmake / toolchain-uefi-aa64.cmake, which set
# PRIME_UEFI_ARCH. See plan.md section 9.3.
#
# clang, lld-link and llvm-ar must be on PATH (or pass CMAKE_C_COMPILER).
# On Windows, scripts/build.ps1 finds the LLVM bundled with Visual Studio.

if(NOT PRIME_UEFI_ARCH)
  message(FATAL_ERROR "PRIME_UEFI_ARCH is not set; use toolchain-uefi-<arch>.cmake")
endif()

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_VERSION 1)

if(PRIME_UEFI_ARCH STREQUAL "x64")
  set(CMAKE_SYSTEM_PROCESSOR x86_64)
  set(_prime_triple x86_64-unknown-windows)
  set(_prime_arch_flags "-mno-red-zone")
elseif(PRIME_UEFI_ARCH STREQUAL "aa64")
  set(CMAKE_SYSTEM_PROCESSOR aarch64)
  set(_prime_triple aarch64-unknown-windows)
  set(_prime_arch_flags "")
else()
  message(FATAL_ERROR "Unsupported PRIME_UEFI_ARCH '${PRIME_UEFI_ARCH}' (x64, aa64)")
endif()

if(NOT CMAKE_C_COMPILER)
  set(CMAKE_C_COMPILER clang)
endif()
# The triple is passed in the flags below as well: when clang runs on a
# Windows host, CMake treats it as simulating MSVC and does not always
# emit --target from CMAKE_C_COMPILER_TARGET.
set(CMAKE_C_COMPILER_TARGET ${_prime_triple})

# No hosted C library: try_compile() must not attempt to link.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

get_filename_component(_prime_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# -nostdlibinc drops the MSVC / Windows SDK headers clang would otherwise
# pick up for a *-windows target; the compiler's own freestanding headers
# (stdint.h, stddef.h, ...) remain, and libc/include supplies the rest.
# /nodefaultlib keeps libcmt/oldnames (embedded by clang for *-windows) out.
# /base:0: EDK2 first tries to load an image at its ImageBase when that is
# above 1 MiB, logging "ConvertPages: failed" before relocating it.
set(CMAKE_C_FLAGS_INIT
  "--target=${_prime_triple} -ffreestanding -fshort-wchar -fno-stack-protector -fno-stack-check \
-mno-stack-arg-probe -fno-exceptions \
-nostdlibinc -isystem \"${_prime_root}/libc/include\" ${_prime_arch_flags}")

set(CMAKE_EXE_LINKER_FLAGS_INIT
  "--target=${_prime_triple} -nostdlib -fuse-ld=lld -Wl,/nodefaultlib -Wl,/base:0 -Wl,/entry:efi_main -Wl,/subsystem:efi_application")

# (The .efi suffix is set per target: the Generic platform resets
# CMAKE_EXECUTABLE_SUFFIX.)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
