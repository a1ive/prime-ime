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
target_link_libraries(prime_tsf PRIVATE prime ole32 oleaut32 uuid user32 gdi32 advapi32)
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
