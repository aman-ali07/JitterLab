# Included by CTest after gtest_discover_tests has registered the test cases.
# gtest_discover_tests(PROPERTIES ...) splits semicolon-separated property values, so the
# sanitizer environment is applied here directly. The options are harmless in non-sanitized builds.
set(_jitterlab_ctest_environment
  "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=1"
  "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"
  "TSAN_OPTIONS=halt_on_error=1")

if(DEFINED jitterlab_tests_TESTS AND NOT "${jitterlab_tests_TESTS}" STREQUAL "")
  set_tests_properties(${jitterlab_tests_TESTS} PROPERTIES
    ENVIRONMENT "${_jitterlab_ctest_environment}")
endif()
