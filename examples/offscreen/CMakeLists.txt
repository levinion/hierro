cmake_minimum_required(VERSION 3.10)
project(offscreen CXX)

# match the engine: public headers use std::expected (C++23+)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# standalone: pull in the hierro lib when not added by a parent project
if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(offscreen main.cpp)
target_link_libraries(offscreen PRIVATE hierro)

# screenshot encoding is an example-only dep; libhierro stays OpenEXR-free
find_package(PkgConfig REQUIRED)
pkg_check_modules(OpenEXR IMPORTED_TARGET REQUIRED OpenEXR)
target_link_libraries(offscreen PRIVATE PkgConfig::OpenEXR)
target_include_directories(offscreen PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
target_compile_definitions(offscreen PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/HierroSlang.cmake)
# shader (same source as ../forward)
hierro_compile_slang(shader
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/shader.slang
  ENTRIES vertMain fragMain
  TARGET offscreen)


# assets
get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
add_custom_target(offscreen_assets ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/models ${ROOT_DIR}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/models ${ROOT_DIR}/dist/models
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures ${ROOT_DIR}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/models ${CMAKE_BINARY_DIR}/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/models ${CMAKE_BINARY_DIR}/models
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures ${CMAKE_BINARY_DIR}/textures
)
add_dependencies(offscreen offscreen_assets)
