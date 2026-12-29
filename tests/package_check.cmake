# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

# Installs the built library and builds examples/ against it as a separate project (run by CTest).
cmake_minimum_required(VERSION 3.20)
file(REMOVE_RECURSE "${WORK}")
# Empty when the library was configured without a build type.
set(CONFIG_ARGS "")
set(CTEST_ARGS "")
if (CONFIG)
  set(CONFIG_ARGS --config ${CONFIG})
  set(CTEST_ARGS -C ${CONFIG})
endif()
function(run)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE text ERROR_VARIABLE text)
  if (NOT result EQUAL 0)
    list(JOIN ARGN " " command)
    message(FATAL_ERROR "${command}\n${text}")
  endif()
endfunction()
run(${CMAKE_COMMAND} --install "${BUILD}" ${CONFIG_ARGS} --prefix "${WORK}/prefix")
run(${CMAKE_COMMAND} -G "${GENERATOR}" -S "${EXAMPLES}" -B "${WORK}/build" "-DCMAKE_PREFIX_PATH=${WORK}/prefix"
  "-DCMAKE_CXX_COMPILER=${CXX}" "-DCMAKE_BUILD_TYPE=${CONFIG}" "-DCMAKE_CXX_FLAGS=${CXX_FLAGS}"
  "-DCMAKE_EXE_LINKER_FLAGS=${LINKER_FLAGS}")
run(${CMAKE_COMMAND} --build "${WORK}/build" ${CONFIG_ARGS})
run(${CMAKE_CTEST_COMMAND} --test-dir "${WORK}/build" ${CTEST_ARGS} --output-on-failure)
