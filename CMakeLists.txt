# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

cmake_minimum_required(VERSION 3.20)

# include/nodelang/version.hpp is the one place that names the version.
file(STRINGS include/nodelang/version.hpp NODELANG_VERSION_LINE REGEX "define NODELANG_VERSION_STRING")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" NODELANG_VERSION "${NODELANG_VERSION_LINE}")
project(nodelang VERSION ${NODELANG_VERSION} LANGUAGES CXX)

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(NODELANG_TOP_LEVEL ON)
else()
  set(NODELANG_TOP_LEVEL OFF)
endif()
option(NODELANG_TOOLS "Build the nodelang CLI, the example, the benchmark and the tests" ${NODELANG_TOP_LEVEL})
option(NODELANG_INSTALL "Generate the install rules and the CMake package" ${NODELANG_TOP_LEVEL})
option(NODELANG_WERROR "Treat compiler warnings as errors (the library's own checks)" OFF)
option(NODELANG_SANITIZE "Build everything here with AddressSanitizer and UndefinedBehaviorSanitizer (GCC, Clang)" OFF)
option(NODELANG_FUZZ "Build the libFuzzer targets in tests/fuzz (Clang)" OFF)

if (NODELANG_SANITIZE)
  if (MSVC)
    message(FATAL_ERROR "NODELANG_SANITIZE needs GCC or Clang")
  endif()
  set(NODELANG_SANITIZE_FLAGS -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_compile_options(${NODELANG_SANITIZE_FLAGS})
  add_link_options(${NODELANG_SANITIZE_FLAGS})
endif()

# Std-only C++17, no exceptions, no third-party dependencies. Two libraries:
#   nodelang::runtime   evaluates compiled NLX programs: all a shipped game needs
#   nodelang::nodelang  the document parser and the NLX compiler; links nodelang::runtime
# src/nodelang.cpp includes the other compiler sources (one translation unit); do not list them here.
add_library(nodelang_runtime STATIC src/nlx_runtime.cpp)
add_library(nodelang STATIC src/nodelang.cpp)
target_compile_definitions(nodelang PRIVATE NODELANG_SPLIT_RUNTIME=1)
target_link_libraries(nodelang PUBLIC nodelang_runtime)
set_target_properties(nodelang_runtime PROPERTIES EXPORT_NAME runtime)
add_library(nodelang::runtime ALIAS nodelang_runtime)
add_library(nodelang::nodelang ALIAS nodelang)

target_include_directories(nodelang_runtime PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_compile_features(nodelang_runtime PUBLIC cxx_std_17)
foreach (target nodelang_runtime nodelang)
  set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
  if (MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8 $<$<BOOL:${NODELANG_WERROR}>:/WX>)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -fno-exceptions $<$<BOOL:${NODELANG_WERROR}>:-Werror>)
  endif()
endforeach()

if (NODELANG_TOOLS)
  add_executable(nodelang_cli tools/nodelang_cli.cpp)
  add_executable(nodelang_tests tests/run_tests.cpp)
  add_executable(nlx_bench tools/nlx_bench.cpp)
  add_executable(nodelang_example examples/quest.cpp)
  add_executable(nodelang_two_copies tests/two_copies.cpp tests/first_copy.cpp)
  set_source_files_properties(tests/two_copies.cpp PROPERTIES
    COMPILE_DEFINITIONS "NODELANG_USER_CONFIG=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/user_config.hpp\"")
  foreach (target nodelang_cli nodelang_tests nlx_bench nodelang_example nodelang_two_copies)
    target_link_libraries(${target} PRIVATE nodelang)
    if (MSVC)
      target_compile_options(${target} PRIVATE /utf-8)
    endif()
  endforeach()

  enable_testing()
  add_test(NAME library COMMAND nodelang_tests ${CMAKE_CURRENT_SOURCE_DIR}/spec/corpus)
  # A short run: it fails on the first allocation inside evaluate.
  add_test(NAME evaluate_allocates_nothing COMMAND nlx_bench 20)
  add_test(NAME two_copies COMMAND nodelang_two_copies)
  add_test(NAME example COMMAND nodelang_example ${CMAKE_CURRENT_SOURCE_DIR}/examples/quest.ng)
  add_test(NAME examples_formatted COMMAND nodelang_cli fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/examples/quest.ng)
  foreach (check dump fmt check_json)
    add_test(NAME cli_${check} COMMAND ${CMAKE_COMMAND} -DCHECK=${check} -DCLI=$<TARGET_FILE:nodelang_cli>
      -DSPEC=${CMAKE_CURRENT_SOURCE_DIR}/spec -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_${check}
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_checks.cmake)
  endforeach()
  # The consumer projects below are built with this build's compiler and flags (a sanitized library needs its runtime).
  string(JOIN " " NODELANG_CONSUMER_CXX_FLAGS ${CMAKE_CXX_FLAGS} ${NODELANG_SANITIZE_FLAGS})
  string(JOIN " " NODELANG_CONSUMER_LINKER_FLAGS ${CMAKE_EXE_LINKER_FLAGS} ${NODELANG_SANITIZE_FLAGS})
  set(NODELANG_CONSUMER_ARGS -DCONFIG=$<CONFIG> -DGENERATOR=${CMAKE_GENERATOR} -DCXX=${CMAKE_CXX_COMPILER}
    "-DCXX_FLAGS=${NODELANG_CONSUMER_CXX_FLAGS}" "-DLINKER_FLAGS=${NODELANG_CONSUMER_LINKER_FLAGS}")
  # add_subdirectory from a parent project: only the two libraries, no tools, tests or install rules.
  add_test(NAME subdirectory COMMAND ${CMAKE_COMMAND} ${NODELANG_CONSUMER_ARGS} -DLIBRARY=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/subdirectory_check -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/subdirectory_check.cmake)
  if (NODELANG_INSTALL)
    # Install, then build examples/ as somebody else's project with find_package(nodelang).
    add_test(NAME package COMMAND ${CMAKE_COMMAND} ${NODELANG_CONSUMER_ARGS} -DBUILD=${CMAKE_CURRENT_BINARY_DIR}
      -DEXAMPLES=${CMAKE_CURRENT_SOURCE_DIR}/examples
      -DWORK=${CMAKE_CURRENT_BINARY_DIR}/package_check -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/package_check.cmake)
  endif()
endif()

if (NODELANG_FUZZ)
  if (NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "NODELANG_FUZZ needs Clang (libFuzzer)")
  endif()
  # Each target compiles the library into itself, so all of it is instrumented. A short run per target:
  #   ctest --test-dir <build> -R fuzz_        (NODELANG_FUZZ_SECONDS each, default 10; seeds from spec/)
  set(NODELANG_FUZZ_SECONDS 10 CACHE STRING "How long each fuzz_ test runs")
  set(NODELANG_FUZZ_FLAGS -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  foreach (name document nlx_text nlx_program)
    add_executable(nodelang_fuzz_${name} tests/fuzz/fuzz_${name}.cpp)
    target_include_directories(nodelang_fuzz_${name} PRIVATE include)
    target_compile_features(nodelang_fuzz_${name} PRIVATE cxx_std_17)
    target_compile_options(nodelang_fuzz_${name} PRIVATE ${NODELANG_FUZZ_FLAGS})
    target_link_options(nodelang_fuzz_${name} PRIVATE ${NODELANG_FUZZ_FLAGS})
  endforeach()
  if (NODELANG_TOOLS)
    # New inputs go to the first folder (in the build), never into spec/.
    set(seeds_document ${CMAKE_CURRENT_SOURCE_DIR}/spec/corpus ${CMAKE_CURRENT_SOURCE_DIR}/spec/fmt)
    set(seeds_nlx_text ${CMAKE_CURRENT_SOURCE_DIR}/spec/nlx)
    set(seeds_nlx_program "")
    foreach (name document nlx_text nlx_program)
      set(work ${CMAKE_CURRENT_BINARY_DIR}/fuzz/${name})
      file(MAKE_DIRECTORY ${work}/corpus)
      add_test(NAME fuzz_${name} COMMAND nodelang_fuzz_${name} -max_total_time=${NODELANG_FUZZ_SECONDS}
        -artifact_prefix=${work}/ ${work}/corpus ${seeds_${name}})
    endforeach()
  endif()
endif()

if (NODELANG_INSTALL)
  include(GNUInstallDirs)
  include(CMakePackageConfigHelpers)
  set(NODELANG_PACKAGE_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/nodelang)
  install(TARGETS nodelang nodelang_runtime EXPORT nodelangTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
  install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(EXPORT nodelangTargets FILE nodelangConfig.cmake NAMESPACE nodelang:: DESTINATION ${NODELANG_PACKAGE_DIR})
  write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/nodelangConfigVersion.cmake COMPATIBILITY SameMinorVersion)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/nodelangConfigVersion.cmake DESTINATION ${NODELANG_PACKAGE_DIR})
  if (NODELANG_TOOLS)
    install(PROGRAMS $<TARGET_FILE:nodelang_cli> DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME nodelang${CMAKE_EXECUTABLE_SUFFIX})
  endif()
endif()
