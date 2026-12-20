# SPDX-License-Identifier: MPL-2.0
# Discover method files independently of the dictionary recipes. Reconfigure
# on edits as well as additions/removals: a method can change dependencies.
set(_scanner "${CMAKE_CURRENT_LIST_DIR}/../tools/methods.py")
file(GLOB _method_files LIST_DIRECTORIES false CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/methods/*/*.ini")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_scanner}" ${_method_files})
set(_built_dicts)
foreach(_output IN LISTS _dict_outputs)
  file(RELATIVE_PATH _rel "${PRIME_ASSET_DIR}" "${_output}")
  list(APPEND _built_dicts "${_rel}")
endforeach()
execute_process(COMMAND "${Python3_EXECUTABLE}" -I "${_scanner}"
    --built ${_built_dicts} --unavailable ${_unavailable_dicts} --files ${_method_files}
  OUTPUT_VARIABLE _method_ids OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
foreach(_ini IN LISTS _method_files)
  get_filename_component(_id "${_ini}" NAME_WE)
  if(_id IN_LIST _method_ids)
    list(APPEND _dict_stage_files "methods/${_id}.ini|${_ini}")
  endif()
endforeach()

# A package copies the whole staging tree. Retire only previously managed
# methods when a source file disappears or an optional dictionary is lost.
foreach(_old IN LISTS PRIME_PREVIOUS_METHODS)
  if(_old MATCHES "^[a-z0-9_][a-z0-9_-]*$" AND NOT _old IN_LIST _method_ids)
    file(REMOVE "${PRIME_STAGE_DIR}/methods/${_old}.ini")
  endif()
endforeach()
set(PRIME_PREVIOUS_METHODS "${_method_ids}" CACHE INTERNAL "Last staged method IDs")

function(prime_method_tests)
  file(GLOB _cases LIST_DIRECTORIES false CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tests/harness/*.txt")
  foreach(_id IN LISTS _method_ids)
    set(_file "${CMAKE_SOURCE_DIR}/tests/harness/${_id}.txt")
    if(_file IN_LIST _cases)
      add_test(NAME harness_${_id}
        COMMAND prime_harness --data "${PRIME_STAGE_DIR}" --method "${_id}" --cases "${_file}")
    endif()
  endforeach()
endfunction()
