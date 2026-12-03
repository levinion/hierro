cmake_minimum_required(VERSION 3.10)
project(scene CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(scene main.cpp)
target_link_libraries(scene PRIVATE hierro::scene)
target_include_directories(scene PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/HierroSlang.cmake)
hierro_compile_slang(scene
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.slang
  ENTRIES vertMain fragMain
  TARGET scene)
