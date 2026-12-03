cmake_minimum_required(VERSION 3.10)
project(ray_query CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(ray_query main.cpp)
target_link_libraries(ray_query PRIVATE hierro)
target_include_directories(ray_query PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
target_compile_definitions(ray_query PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/HierroSlang.cmake)
hierro_compile_slang(ray_query
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/ray_query.slang
  ENTRIES compMain
  TARGET ray_query
  NO_BINDLESS
  NO_DESCRIPTOR_HEAP
  EXTRA_FLAGS -capability spvRayQueryKHR)
