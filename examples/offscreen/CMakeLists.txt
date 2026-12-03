cmake_minimum_required(VERSION 3.10)
project(offscreen CXX)

# match the engine: public headers use std::expected (C++23+)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# standalone: pull in the hierro lib when not added by a parent project
if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(OpenEXR QUIET IMPORTED_TARGET OpenEXR)
endif()
if(NOT OpenEXR_FOUND)
  message(STATUS "Skipping offscreen example: OpenEXR not found")
  return()
endif()

add_executable(offscreen main.cpp)
target_link_libraries(offscreen PRIVATE hierro)

# screenshot encoding is an example-only dep; libhierro stays OpenEXR-free
target_link_libraries(offscreen PRIVATE PkgConfig::OpenEXR)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/HierroSlang.cmake)
# headless forward shader
hierro_compile_slang(shader
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/shader.slang
  ENTRIES vertMain fragMain
  TARGET offscreen)


# assets
