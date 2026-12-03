cmake_minimum_required(VERSION 3.10)
project(scene CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(scene main.cpp)
target_link_libraries(scene PRIVATE hierro::scene)

get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
add_custom_target(scene_assets ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/models ${ROOT_DIR}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/models ${ROOT_DIR}/dist/models
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures ${ROOT_DIR}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/models ${CMAKE_BINARY_DIR}/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/models ${CMAKE_BINARY_DIR}/models
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures ${CMAKE_BINARY_DIR}/textures
)
add_dependencies(scene scene_assets)
