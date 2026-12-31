cmake_minimum_required(VERSION 3.10)
project(scene CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(scene main.cpp)
target_link_libraries(scene PRIVATE hierro::app)
if(TARGET hierro::ipc)
  target_link_libraries(scene PRIVATE hierro::ipc)
  target_compile_definitions(scene PRIVATE HIERRO_HAS_IPC=1)
endif()
target_compile_definitions(scene PRIVATE
  HIERRO_EXAMPLE_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../assets")
