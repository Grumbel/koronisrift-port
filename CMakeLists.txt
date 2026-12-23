# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

cmake_minimum_required(VERSION 3.20)
project(koronisrift VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(koronis_core STATIC
  src/chips.c src/d64.cpp src/drive.cpp src/machine.cpp src/trace.cpp)
target_include_directories(koronis_core PUBLIC src)
target_include_directories(koronis_core SYSTEM PUBLIC third_party/chips)
target_compile_options(koronis_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)

add_executable(koronis-headless src/headless.cpp)
target_compile_options(koronis-headless PRIVATE -Wall -Wextra)
target_link_libraries(koronis-headless PRIVATE koronis_core)

find_package(SDL3 REQUIRED CONFIG)
add_executable(koronisrift src/main.cpp)
target_compile_options(koronisrift PRIVATE -Wall -Wextra)
target_link_libraries(koronisrift PRIVATE koronis_core SDL3::SDL3)
install(TARGETS koronisrift RUNTIME DESTINATION bin)

enable_testing()
add_executable(test_drive tests/test_drive.cpp)
target_link_libraries(test_drive PRIVATE koronis_core)
add_test(NAME drive COMMAND test_drive)
