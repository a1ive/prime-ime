# SPDX-License-Identifier: MPL-2.0
set(PRIME_MOZC_DIR "${PRIME_DEPS_DIR}/mozc" CACHE PATH "Mozc OSS checkout")
set(_mozc "${PRIME_MOZC_DIR}/src")
if(NOT EXISTS "${_mozc}/data/dictionary_oss/dictionary00.txt")
  message(WARNING "Mozc dictionary_oss not found: Japanese is not built")
  return()
endif()
set(PRIME_HAVE_JAPANESE ON)
set(_jp "${CMAKE_BINARY_DIR}/dictgen/mozc")
set(_oss "${_mozc}/data/dictionary_oss")
set(_rules "${_mozc}/data/rules")
set(_preedit "${_mozc}/data/preedit")
file(GLOB _lexicon CONFIGURE_DEPENDS "${_oss}/dictionary0*.txt")
set(_inputs "${_jp}/full.tsv" "${_jp}/lite.tsv" "${_jp}/reference"
    "${_jp}/penalties" "${_jp}/boundaries" "${_jp}/romaji" "${_jp}/halfwidth"
    "${_jp}/mozc_segmenter.inc" "${_jp}/mozc-penalties")
add_custom_command(OUTPUT ${_inputs}
  COMMAND Python3::Interpreter -B "${CMAKE_SOURCE_DIR}/tools/dictgen/mozc.py" "${_mozc}" "${_jp}"
  DEPENDS tools/dictgen/mozc.py ${_lexicon} "${_oss}/id.def" "${_oss}/connection_single_column.txt"
    "${_rules}/boundary.def" "${_rules}/special_pos.def" "${_rules}/segmenter.def"
    "${_rules}/pos_matcher_rule.def"
    "${_preedit}/romanji-hiragana.tsv" "${_preedit}/fullwidthkatakana-halfwidthkatakana.tsv"
    "${_mozc}/converter/gen_segmenter_code.py" "${_mozc}/converter/gen_boundary_data.py"
  VERBATIM)
foreach(_profile full lite reference)
  set(_quantize --quantize)
  set(_vocab "${_jp}/full.tsv")
  if(_profile STREQUAL "reference")
    set(_quantize)
    set(_output "${_jp}/reference.dict")
  elseif(_profile STREQUAL "lite")
    set(_vocab "${_jp}/lite.tsv")
    set(_output "${PRIME_STAGE_DIR}/dict/japanese-lite.dict")
  else()
    set(_output "${PRIME_STAGE_DIR}/dict/japanese.dict")
  endif()
  add_custom_command(OUTPUT "${_output}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_STAGE_DIR}/dict"
    COMMAND "${PRIME_DICTTOOL}" build -k japanese ${_quantize} --grammar "${_jp}/penalties" "${_jp}/reference"
            "${_jp}/boundaries" "${_jp}/romaji" "${_jp}/halfwidth" -o "${_output}" "${_vocab}"
    DEPENDS ${_inputs} ${PRIME_DICTTOOL_DEP} VERBATIM)
  if(_profile STREQUAL "reference")
    if(NOT PRIME_UEFI)
      add_custom_target(japanese_reference DEPENDS "${_output}")
    endif()
  else()
    list(APPEND _dict_outputs "${_output}")
  endif()
endforeach()
list(APPEND _dict_stage_files
  "methods/japanese.ini|${CMAKE_SOURCE_DIR}/methods/japanese/japanese.ini"
  "methods/japanese-lite.ini|${CMAKE_SOURCE_DIR}/methods/japanese/japanese-lite.ini"
  "licenses/Mozc-BSD-3-Clause.txt|${PRIME_MOZC_DIR}/LICENSE"
  "licenses/Mozc-dictionary.txt|${_oss}/README.txt")
