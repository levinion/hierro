cmake_minimum_required(VERSION 3.10)
project(scene CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(scene main.cpp)
if(TARGET hierro::debug)
  target_link_libraries(scene PRIVATE hierro::debug hierro::scene hierro::window hierro::ui)
  target_compile_definitions(scene PRIVATE HIERRO_DEBUG_UI=1)
else()
  target_link_libraries(scene PRIVATE hierro::scene hierro::ui)
endif()
