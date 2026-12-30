cmake_minimum_required(VERSION 3.20)
project(JitterLab VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(JITTERLAB_BUILD_TESTS "Build JitterLab tests" ON)
set(JITTERLAB_SANITIZE "" CACHE STRING "Sanitizers: address,undefined or thread")

# Benchmarks and the demo default to an optimized build; tests run in Release too.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(cmake/Sanitizers.cmake)

find_package(Threads REQUIRED)

# Explicit source lists: a missing deliverable must fail configure instead of silently shrinking
# a target (no file(GLOB ...)).
set(JITTERLAB_CORE_SOURCES
  src/benchmark.cpp
  src/cli.cpp
  src/clock.cpp
  src/collector.cpp
  src/impairment.cpp
  src/jitter_buffer.cpp
  src/metrics.cpp
  src/protocol.cpp
  src/receiver.cpp
  src/report.cpp
  src/report_json.cpp
  src/runtime.cpp
  src/sender.cpp
  src/transport_udp.cpp
)

add_library(jitterlab_core STATIC ${JITTERLAB_CORE_SOURCES})
target_include_directories(jitterlab_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(jitterlab_core PUBLIC Threads::Threads)
target_compile_options(jitterlab_core PRIVATE -Wall -Wextra -Wpedantic -Werror)

set(_jitterlab_sanitizers "${JITTERLAB_SANITIZE}")
if(_jitterlab_sanitizers STREQUAL "")
  set(_jitterlab_sanitizers "none")
endif()
target_compile_definitions(jitterlab_core PUBLIC
  "JITTERLAB_BUILD_TYPE=\"$<IF:$<BOOL:$<CONFIG>>,$<CONFIG>,unknown>\""
  "JITTERLAB_SANITIZERS=\"${_jitterlab_sanitizers}\""
)
jitterlab_apply_sanitizers(jitterlab_core)

add_executable(jitterlab src/main.cpp)
target_link_libraries(jitterlab PRIVATE jitterlab_core)
target_compile_options(jitterlab PRIVATE -Wall -Wextra -Wpedantic -Werror)
jitterlab_apply_sanitizers(jitterlab)

if(JITTERLAB_BUILD_TESTS)
  enable_testing()
  include(CTest)
  find_package(GTest CONFIG QUIET)
  if(NOT GTest_FOUND)
    message(STATUS "GTest not found; using FetchContent v1.14.0")
    include(FetchContent)
    FetchContent_Declare(googletest
      URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.tar.gz
      URL_HASH SHA256=8ad598c73ad796e0d8280b082cebd82a630d73e73cd3c70057938a6501bba5d7
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
  else()
    message(STATUS "GTest found via find_package")
  endif()

  set(JITTERLAB_TEST_SOURCES
    tests/test_smoke.cpp
    tests/test_protocol.cpp
    tests/test_impairment.cpp
    tests/test_jitter_buffer.cpp
    tests/test_metrics.cpp
    tests/test_report.cpp
    tests/test_cli.cpp
    tests/test_runtime.cpp
    tests/test_loopback.cpp
  )
  add_executable(jitterlab_tests ${JITTERLAB_TEST_SOURCES})
  target_include_directories(jitterlab_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  target_link_libraries(jitterlab_tests PRIVATE jitterlab_core GTest::gtest_main)
  target_compile_definitions(jitterlab_tests PRIVATE
    JITTERLAB_BINARY_PATH="$<TARGET_FILE:jitterlab>")
  target_compile_options(jitterlab_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
  jitterlab_apply_sanitizers(jitterlab_tests)
  include(GoogleTest)

  # Tests share sockets, ports and timing-sensitive loopback runs, so run them serially under
  # CTest with a hard timeout. Sanitizer environment is applied in the included CTest script
  # because gtest_discover_tests splits semicolon-separated property values. PRE_TEST discovery
  # avoids executing test binaries at configure/build time (TSan cannot run there).
  gtest_discover_tests(jitterlab_tests
    DISCOVERY_MODE PRE_TEST
    DISCOVERY_TIMEOUT 30
    PROPERTIES
      TIMEOUT 120
      RUN_SERIAL TRUE
  )
  set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/ctest_environment.cmake")
endif()

# Packaging (v1.0 release assets): .deb and .tar.gz with the jitterlab binary + docs.
include(GNUInstallDirs)
install(TARGETS jitterlab RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES README.md LICENSE DESTINATION "share/doc/jitterlab")

set(CPACK_PACKAGE_NAME "jitterlab")
set(CPACK_PACKAGE_VENDOR "Aman Ali")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
  "C++17 Linux loopback UDP impairment, jitter-buffer, and measurement engine")
set(CPACK_PACKAGE_CONTACT "Aman Ali <aliaman11072003@gmail.com>")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_RESOURCE_FILE_README "${CMAKE_CURRENT_SOURCE_DIR}/README.md")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "Aman Ali <aliaman11072003@gmail.com>")
set(CPACK_DEBIAN_PACKAGE_SECTION "net")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/aman-ali07/JitterLab")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_PACKAGE_FILE_NAME "jitterlab-${PROJECT_VERSION}-Linux-x86_64")
set(CPACK_GENERATOR "DEB;TGZ")
include(CPack)
