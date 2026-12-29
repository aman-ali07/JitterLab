set(_jitterlab_allowed_sanitizers address undefined thread)

function(jitterlab_apply_sanitizers target)
  if(NOT JITTERLAB_SANITIZE)
    return()
  endif()

  string(REPLACE "," ";" _jitterlab_sanitizer_list "${JITTERLAB_SANITIZE}")
  foreach(_sanitizer IN LISTS _jitterlab_sanitizer_list)
    if(NOT _sanitizer IN_LIST _jitterlab_allowed_sanitizers)
      message(FATAL_ERROR "Unsupported sanitizer '${_sanitizer}'")
    endif()
  endforeach()

  if("thread" IN_LIST _jitterlab_sanitizer_list AND
     (("address" IN_LIST _jitterlab_sanitizer_list) OR
      ("undefined" IN_LIST _jitterlab_sanitizer_list)))
    message(FATAL_ERROR "thread sanitizer cannot be combined with address/undefined")
  endif()

  string(JOIN "," _jitterlab_sanitizer_flags ${_jitterlab_sanitizer_list})
  set(_jitterlab_sanitizer_compile_options
    -fsanitize=${_jitterlab_sanitizer_flags}
    -fno-omit-frame-pointer
    -g
    -O1)
  if("address" IN_LIST _jitterlab_sanitizer_list OR
     "undefined" IN_LIST _jitterlab_sanitizer_list)
    list(APPEND _jitterlab_sanitizer_compile_options -fno-sanitize-recover=all)
  endif()
  target_compile_options(${target} PRIVATE ${_jitterlab_sanitizer_compile_options})
  target_link_options(${target} PRIVATE -fsanitize=${_jitterlab_sanitizer_flags})
endfunction()
