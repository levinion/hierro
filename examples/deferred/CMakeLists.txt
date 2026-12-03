cmake_minimum_required(VERSION 3.10)
project(deferred CXX)

# match the engine: public headers use std::expected (C++23+)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# standalone: pull in the hierro lib when not added by a parent project
if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

# Windowing (GLFW) is engine-internal in libhierro — no per-example
# backend sources or windowing deps here (glfw3 comes transitively).
add_executable(deferred main.cpp)
target_link_libraries(deferred PRIVATE hierro)
target_include_directories(deferred PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
target_compile_definitions(deferred PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/HierroSlang.cmake)
hierro_compile_slang(gbuffer
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/gbuffer.slang
  ENTRIES vertMain fragMain
  TARGET deferred)
hierro_compile_slang(lighting
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/lighting.slang
  ENTRIES vertMain fragMain
  TARGET deferred)


get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
add_custom_target(deferred_assets ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/models ${ROOT_DIR}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/models ${ROOT_DIR}/dist/models
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures ${ROOT_DIR}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/models ${CMAKE_BINARY_DIR}/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/models ${CMAKE_BINARY_DIR}/models
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures ${CMAKE_BINARY_DIR}/textures
)
add_dependencies(deferred deferred_assets)
