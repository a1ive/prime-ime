# SPDX-License-Identifier: MPL-2.0
# Traditional Chinese and Cantonese methods (plan.md M7). Each method is a
# Rime dictionary run through dictgen and dicttool; nothing here needs C code.

set(_essay_tc "${PRIME_RIME_ESSAY_DIR}/essay.txt")

# Cangjie 5 (rime-cangjie). Characters only: the encoder rules that derive
# phrase codes from rime-essay are not implemented; essay gives the
# characters their frequencies (use_preset_vocabulary).
set(_cj "${PRIME_RIME_CANGJIE_DIR}")
set(_cj_tables "${_cj}/cangjie5.dict.yaml" "${_cj}/cangjie5.base.dict.yaml"
    "${_cj}/cangjie5.stem.dict.yaml" "${_cj}/cangjie5.extended.dict.yaml")
if(EXISTS "${_cj}/cangjie5.dict.yaml" AND EXISTS "${_essay_tc}")
  set(_tsv "${CMAKE_BINARY_DIR}/dictgen/cangjie5.tsv")
  add_custom_command(
    OUTPUT "${_tsv}"
    COMMAND Python3::Interpreter -I "${_dictgen}" rime-table "${_cj}/cangjie5.dict.yaml"
            -o "${_tsv}" --name cangjie5 --source rime-cangjie --license LGPL-3.0-only
            --vocabulary "${_essay_tc}" --vocabulary-source rime-essay --exclude "[^a-z]"
    DEPENDS "${_dictgen}" ${_cj_tables} "${_essay_tc}"
    COMMENT "dictgen: cangjie5.tsv"
    VERBATIM)
  add_custom_command(
    OUTPUT "${PRIME_STAGE_DIR}/dict/cangjie5.dict"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_STAGE_DIR}/dict"
    COMMAND "${PRIME_DICTTOOL}" build -k table -o "${PRIME_STAGE_DIR}/dict/cangjie5.dict" "${_tsv}"
    DEPENDS "${_tsv}" ${PRIME_DICTTOOL_DEP}
    COMMENT "dicttool: cangjie5.dict"
    VERBATIM)
  list(APPEND _dict_outputs "${PRIME_STAGE_DIR}/dict/cangjie5.dict")
  list(APPEND _dict_stage_files
    "methods/cangjie5.ini|${CMAKE_SOURCE_DIR}/methods/cangjie/cangjie5.ini"
    "licenses/rime-cangjie-LGPL-3.0.txt|${_cj}/LICENSE"
    "licenses/essay-LGPL-3.0.txt|${PRIME_RIME_ESSAY_DIR}/LICENSE")
  set(PRIME_HAVE_CANGJIE ON)
else()
  message(WARNING "rime-cangjie or rime-essay not found: cangjie5 is not built")
endif()

# Quick 5 (rime-quick): the first and last Cangjie codes of cangjie5.base
# plus quick5.supplement, as rime-quick's speller derives them.
set(_qk "${PRIME_RIME_QUICK_DIR}")
if(EXISTS "${_qk}/quick5.dict.yaml" AND EXISTS "${_cj}/cangjie5.base.dict.yaml" AND
   EXISTS "${_essay_tc}")
  set(_tsv "${CMAKE_BINARY_DIR}/dictgen/quick5.tsv")
  add_custom_command(
    OUTPUT "${_tsv}"
    COMMAND Python3::Interpreter -I "${_dictgen}" rime-table "${_qk}/quick5.dict.yaml"
            --import-dir "${_cj}" -o "${_tsv}" --name quick5 --source "rime-quick, rime-cangjie"
            --license LGPL-3.0-only --vocabulary "${_essay_tc}" --vocabulary-source rime-essay
            --xform "^([a-y])[a-z]+([a-z])$" "\\1\\2" --exclude "[^a-z]"
    DEPENDS "${_dictgen}" "${_qk}/quick5.dict.yaml" "${_qk}/quick5.supplement.dict.yaml"
            "${_cj}/cangjie5.base.dict.yaml" "${_essay_tc}"
    COMMENT "dictgen: quick5.tsv"
    VERBATIM)
  add_custom_command(
    OUTPUT "${PRIME_STAGE_DIR}/dict/quick5.dict"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_STAGE_DIR}/dict"
    COMMAND "${PRIME_DICTTOOL}" build -k table -o "${PRIME_STAGE_DIR}/dict/quick5.dict" "${_tsv}"
    DEPENDS "${_tsv}" ${PRIME_DICTTOOL_DEP}
    COMMENT "dicttool: quick5.dict"
    VERBATIM)
  list(APPEND _dict_outputs "${PRIME_STAGE_DIR}/dict/quick5.dict")
  list(APPEND _dict_stage_files
    "methods/quick5.ini|${CMAKE_SOURCE_DIR}/methods/cangjie/quick5.ini"
    "licenses/rime-quick-LGPL-3.0.txt|${_qk}/LICENSE"
    "licenses/rime-cangjie-LGPL-3.0.txt|${_cj}/LICENSE"
    "licenses/essay-LGPL-3.0.txt|${PRIME_RIME_ESSAY_DIR}/LICENSE")
  set(PRIME_HAVE_QUICK ON)
else()
  message(WARNING "rime-quick, rime-cangjie or rime-essay not found: quick5 is not built")
endif()

# Jyutping (rime-cantonese jyut6ping3 with essay-cantonese). Tones are
# optional when typing, so the dictionary keys are toneless syllables. The
# compiled dictionary is distributed under ODbL with CC-BY attribution.
set(_yue "${PRIME_RIME_CANTONESE_DIR}")
set(_yue_tables "${_yue}/jyut6ping3.dict.yaml" "${_yue}/jyut6ping3.chars.dict.yaml"
    "${_yue}/jyut6ping3.words.dict.yaml" "${_yue}/jyut6ping3.phrase.dict.yaml"
    "${_yue}/jyut6ping3.lettered.dict.yaml" "${_yue}/jyut6ping3.maps.dict.yaml"
    "${_yue}/essay-cantonese.txt")
if(EXISTS "${_yue}/jyut6ping3.dict.yaml" AND EXISTS "${_yue}/essay-cantonese.txt")
  set(_tsv "${CMAKE_BINARY_DIR}/dictgen/jyutping.tsv")
  add_custom_command(
    OUTPUT "${_tsv}"
    COMMAND Python3::Interpreter -I "${_dictgen}" rime-pinyin "${_yue}/jyut6ping3.dict.yaml"
            --vocabulary "${_yue}/essay-cantonese.txt" --vocabulary-source essay-cantonese
            --strip-tones --corrections none -o "${_tsv}" --name jyutping
            --source rime-cantonese --license "ODbL-1.0 AND CC-BY-4.0"
    DEPENDS "${_dictgen}" ${_yue_tables}
    COMMENT "dictgen: jyutping.tsv"
    VERBATIM)
  add_custom_command(
    OUTPUT "${PRIME_STAGE_DIR}/dict/jyutping.dict"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_STAGE_DIR}/dict"
    COMMAND "${PRIME_DICTTOOL}" build -k phonetic -o "${PRIME_STAGE_DIR}/dict/jyutping.dict" "${_tsv}"
    DEPENDS "${_tsv}" ${PRIME_DICTTOOL_DEP}
    COMMENT "dicttool: jyutping.dict"
    VERBATIM)
  list(APPEND _dict_outputs "${PRIME_STAGE_DIR}/dict/jyutping.dict")
  list(APPEND _dict_stage_files
    "methods/jyutping.ini|${CMAKE_SOURCE_DIR}/methods/jyutping/jyutping.ini"
    "licenses/rime-cantonese-ODbL-1.0.txt|${_yue}/LICENSE-ODbL"
    "licenses/rime-cantonese-CC-BY-4.0.txt|${_yue}/LICENSE-CC-BY")
  set(PRIME_HAVE_JYUTPING ON)
else()
  message(WARNING "rime-cantonese not found in ${_yue}: jyutping is not built")
endif()

# Bopomofo (Zhuyin on the Dachen layout): luna_pinyin readings and
# rime-essay, both Traditional, with each syllable respelled as the Dachen
# keys of its Zhuyin (rime-bopomofo zhuyin.yaml). Tones are typed as
# optional syllable separators; the dictionary is toneless.
set(_luna_tc "${PRIME_RIME_LUNA_DIR}/luna_pinyin.dict.yaml")
if(EXISTS "${_luna_tc}" AND EXISTS "${_essay_tc}")
  set(_tsv "${CMAKE_BINARY_DIR}/dictgen/bopomofo.tsv")
  add_custom_command(
    OUTPUT "${_tsv}"
    COMMAND Python3::Interpreter -I "${_dictgen}" rime-pinyin "${_luna_tc}"
            --vocabulary "${_essay_tc}" --vocabulary-source rime-essay
            --spelling zhuyin-dachen --corrections none -o "${_tsv}" --name bopomofo
            --source "rime-luna-pinyin, rime-bopomofo" --license LGPL-3.0-only
    DEPENDS "${_dictgen}" "${_luna_tc}" "${_essay_tc}"
    COMMENT "dictgen: bopomofo.tsv"
    VERBATIM)
  add_custom_command(
    OUTPUT "${PRIME_STAGE_DIR}/dict/bopomofo.dict"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PRIME_STAGE_DIR}/dict"
    COMMAND "${PRIME_DICTTOOL}" build -k phonetic -o "${PRIME_STAGE_DIR}/dict/bopomofo.dict" "${_tsv}"
    DEPENDS "${_tsv}" ${PRIME_DICTTOOL_DEP}
    COMMENT "dicttool: bopomofo.dict"
    VERBATIM)
  list(APPEND _dict_outputs "${PRIME_STAGE_DIR}/dict/bopomofo.dict")
  list(APPEND _dict_stage_files
    "methods/bopomofo.ini|${CMAKE_SOURCE_DIR}/methods/bopomofo/bopomofo.ini"
    "licenses/rime-luna-pinyin-LGPL-3.0.txt|${PRIME_RIME_LUNA_DIR}/LICENSE"
    "licenses/essay-LGPL-3.0.txt|${PRIME_RIME_ESSAY_DIR}/LICENSE")
  set(PRIME_HAVE_BOPOMOFO ON)
else()
  message(WARNING "rime-luna-pinyin or rime-essay not found: bopomofo is not built")
endif()
