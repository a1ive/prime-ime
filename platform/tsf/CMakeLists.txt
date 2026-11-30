# SPDX-License-Identifier: MPL-2.0
#
# PrimeTsf.dll: PRIME as a Windows TSF input method (plan.md §7.4).
# Win32 + GDI only; C++ without exceptions, RTTI or the C++ library.

add_library(prime_tsf SHARED
  dll.cpp
  engine.cpp
  text_service.cpp
  composition.cpp
  display_attr.cpp
  candidate_window.cpp
  langbar.cpp
  PrimeTsf.def
  prime.rc
  ../win32/win32_key_translate.c
  ../win32/win32_utf16.c)
target_include_directories(prime_tsf PRIVATE . ../win32)

# Windows 7 (x86 / x64; Windows on ARM64 starts with 10): the YY-Thunks
# import libraries (scripts/fetch-deps.ps1) take the place of the SDK ones,
# and functions newer than Windows 7 (GetDpiForWindow, ...) are looked up
# when first called, with the fallbacks of its ThunksList.md. Every library
# of the directory is named by its path and before the others: clang puts
# the SDK directories before -L ones, and lld-link then skips a library
# whose file name it has seen, so -lkernel32 and the libraries the thunks
# ask for by /DEFAULTLIB (runtimeobject.lib, ...) are the YY-Thunks ones.
set(_yy_libs)
if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "^(x64|X86)$")
  string(TOLOWER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" _yy_arch)
  set(_yy_dir "${PRIME_YY_THUNKS_DIR}/Lib/6.1.7600.0/${_yy_arch}")
  if(NOT EXISTS "${_yy_dir}/kernel32.Lib")
    message(FATAL_ERROR "YY-Thunks not found in ${PRIME_YY_THUNKS_DIR} "
      "(scripts/fetch-deps.ps1 -WindowsOnly, or set PRIME_YY_THUNKS_DIR)")
  endif()
  file(GLOB _yy_libs "${_yy_dir}/*.lib")
  # vertdll.lib (VBS enclaves) exports memcpy & co., which belong to the CRT.
  list(FILTER _yy_libs EXCLUDE REGEX "/vertdll\\.lib$")
  list(SORT _yy_libs)
  # Not LINKER:, which splits at the comma.
  target_link_options(prime_tsf PRIVATE "SHELL:-Xlinker /SUBSYSTEM:WINDOWS,6.01")
  # Only with the static CRT (win-* presets): the CRT DLLs of other builds
  # (the debug sdl one) are not part of Windows.
  if(CMAKE_MSVC_RUNTIME_LIBRARY AND NOT CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_custom_command(TARGET prime_tsf POST_BUILD
      COMMAND Python3::Interpreter -I "${CMAKE_SOURCE_DIR}/tools/check_win7_imports.py"
        "${PRIME_YY_THUNKS_DIR}/Config/${_yy_arch}/6.1.7600.txt" "$<TARGET_FILE:prime_tsf>"
      COMMENT "Checking the imports of PrimeTsf.dll against Windows 7"
      VERBATIM)
  endif()
endif()
target_link_libraries(prime_tsf PRIVATE ${_yy_libs} prime ole32 oleaut32 uuid user32 gdi32 advapi32)
target_compile_definitions(prime_tsf PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS
  _WIN32_WINNT=0x0A00 WINVER=0x0A00)
set_target_properties(prime_tsf PROPERTIES
  OUTPUT_NAME PrimeTsf
  PREFIX ""
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${PRIME_TSF_OUTPUT_DIR}"
  LIBRARY_OUTPUT_DIRECTORY "${PRIME_TSF_OUTPUT_DIR}")
target_compile_options(prime_tsf PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
prime_warnings(prime_tsf)
