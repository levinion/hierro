cmake_minimum_required(VERSION 3.10)
project(life CXX)

# match the engine: public headers use std::expected (C++23+)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# standalone: pull in the hierro lib when not added by a parent project
if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

# Windowing lives in the optional hierro::window module; examples link it
# explicitly and keep no platform backend sources of their own.
add_executable(life main.cpp)
target_link_libraries(life PRIVATE hierro hierro::window)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/HierroSlang.cmake)
# shaders: life is compute (compMain), display is graphics (vert/fragMain)
hierro_compile_slang(life
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/life.slang
  ENTRIES compMain
  TARGET life)
hierro_compile_slang(display
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/display.slang
  ENTRIES vertMain fragMain
  TARGET life)
