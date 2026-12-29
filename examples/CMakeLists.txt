# Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

# The example as a project of its own, against an installed nodelang:
#   cmake -S examples -B build -DCMAKE_PREFIX_PATH=<install prefix>
cmake_minimum_required(VERSION 3.20)
project(nodelang_quest LANGUAGES CXX)
find_package(nodelang 0.6 REQUIRED)
add_executable(quest quest.cpp)
target_link_libraries(quest PRIVATE nodelang::nodelang)
enable_testing()
add_test(NAME quest COMMAND quest ${CMAKE_CURRENT_SOURCE_DIR}/quest.ng)
