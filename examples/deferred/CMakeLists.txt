cmake_minimum_required(VERSION 3.10)
project(deferred CXX)

# match the engine: public headers use std::expected (C++23+)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# standalone: pull in the hierro lib when not added by a parent project
if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

# Windowing lives in the optional hierro::window module; examples link it
# explicitly and keep no platform backend sources of their own.
add_executable(deferred main.cpp)
target_link_libraries(deferred PRIVATE hierro hierro::window)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/HierroSlang.cmake)
hierro_compile_slang(gbuffer
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/gbuffer.slang
  ENTRIES vertMain fragMain
  TARGET deferred)
hierro_compile_slang(lighting
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/lighting.slang
  ENTRIES vertMain fragMain
  TARGET deferred)
