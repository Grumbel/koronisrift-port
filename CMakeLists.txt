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
  src/chips.c src/d64.cpp src/drive.cpp src/legend.cpp src/machine.cpp src/menu.cpp src/models.cpp
  src/rift.cpp src/rift_controls.cpp src/savestates.cpp src/shapes.cpp src/trace.cpp)
target_include_directories(koronis_core PUBLIC src)
target_include_directories(koronis_core SYSTEM PUBLIC third_party/chips)
target_compile_options(koronis_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)

find_package(SDL3 REQUIRED CONFIG)
find_package(PkgConfig REQUIRED)
pkg_check_modules(EPOXY REQUIRED IMPORTED_TARGET epoxy)
add_library(koronis_gl STATIC
  src/gl_window.cpp src/overlay.cpp src/renderer.cpp src/vr.cpp)
target_compile_options(koronis_gl PRIVATE -Wall -Wextra)
target_link_libraries(koronis_gl PUBLIC koronis_core SDL3::SDL3 PkgConfig::EPOXY)

# Head-mounted displays, --vr
find_package(OpenXR CONFIG)
option(KORONIS_OPENXR "Support head-mounted displays with OpenXR" ${OpenXR_FOUND})
if(KORONIS_OPENXR)
  find_package(OpenXR REQUIRED CONFIG)
  find_package(X11 REQUIRED)
  target_compile_definitions(koronis_gl PRIVATE KORONIS_OPENXR)
  target_link_libraries(koronis_gl PRIVATE OpenXR::openxr_loader X11::X11 ${CMAKE_DL_LIBS})
endif()
message(STATUS "OpenXR (--vr): ${KORONIS_OPENXR}")

add_executable(koronis-headless src/headless.cpp)
target_compile_options(koronis-headless PRIVATE -Wall -Wextra)
target_link_libraries(koronis-headless PRIVATE koronis_gl)

add_executable(koronisrift src/main.cpp)
target_compile_options(koronisrift PRIVATE -Wall -Wextra)
target_link_libraries(koronisrift PRIVATE koronis_gl)
install(TARGETS koronisrift RUNTIME DESTINATION bin)

enable_testing()
add_executable(test_drive tests/test_drive.cpp)
target_link_libraries(test_drive PRIVATE koronis_core)
add_test(NAME drive COMMAND test_drive)
add_executable(test_rift tests/test_rift.cpp)
target_link_libraries(test_rift PRIVATE koronis_core)
add_test(NAME rift COMMAND test_rift)
add_executable(test_vr tests/test_vr.cpp)
target_link_libraries(test_vr PRIVATE koronis_core)
add_test(NAME vr COMMAND test_vr)
add_executable(test_controls tests/test_controls.cpp)
target_link_libraries(test_controls PRIVATE koronis_core)
add_test(NAME controls COMMAND test_controls)
add_executable(test_models tests/test_models.cpp)
target_link_libraries(test_models PRIVATE koronis_core)
add_test(NAME models COMMAND test_models)
add_executable(test_menu tests/test_menu.cpp)
target_link_libraries(test_menu PRIVATE koronis_core)
add_test(NAME menu COMMAND test_menu)
