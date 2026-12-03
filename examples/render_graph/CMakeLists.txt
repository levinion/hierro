cmake_minimum_required(VERSION 3.10)
project(render_graph CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(render_graph main.cpp)
target_link_libraries(render_graph PRIVATE hierro hierro::window)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/HierroSlang.cmake)
hierro_compile_slang(render_graph_gbuffer
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/gbuffer.slang
  ENTRIES vertMain fragMain
  TARGET render_graph)
hierro_compile_slang(render_graph_lighting
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/lighting.slang
  ENTRIES vertMain fragMain
  TARGET render_graph)
hierro_compile_slang(render_graph_life
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/life.slang
  ENTRIES compMain
  TARGET render_graph)
hierro_compile_slang(render_graph_display
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/display.slang
  ENTRIES vertMain fragMain
  TARGET render_graph)
hierro_compile_slang(render_graph_offscreen
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/shader.slang
  ENTRIES vertMain fragMain
  TARGET render_graph)
