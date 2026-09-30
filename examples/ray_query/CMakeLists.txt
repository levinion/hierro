cmake_minimum_required(VERSION 3.10)
project(ray_query CXX)

set(CMAKE_CXX_STANDARD 26)

if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(ray_query main.cpp)
target_link_libraries(ray_query PRIVATE hierro)
target_include_directories(ray_query PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
target_compile_definitions(ray_query PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)

find_program(SLANGC_EXECUTABLE slangc HINTS /opt/shader-slang-bin/bin /usr/local/bin NO_DEFAULT_PATH)
find_program(SLANGC_EXECUTABLE_FALLBACK slangc)
if(NOT SLANGC_EXECUTABLE AND SLANGC_EXECUTABLE_FALLBACK)
  set(SLANGC_EXECUTABLE ${SLANGC_EXECUTABLE_FALLBACK})
endif()
if(NOT SLANGC_EXECUTABLE)
  message(FATAL_ERROR "slangc not found (required to build the ray-query example shader)")
endif()

set(RAY_QUERY_SLANG_FLAGS
  "-target;spirv;-profile;spirv_1_6;-g;-capability;SPV_KHR_untyped_pointers;-capability;SPV_KHR_physical_storage_buffer;-capability;spvRayQueryKHR;-emit-spirv-directly;-fvk-use-entrypoint-name;-entry;compMain")
get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
set(SHADER_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/ray_query.slang)
set(SHADER_OUT ${ROOT_DIR}/dist/shaders/ray_query.spv)
set(SHADER_BUILD_OUT ${CMAKE_BINARY_DIR}/shaders/ray_query.spv)
add_custom_command(
  OUTPUT ${SHADER_OUT} ${SHADER_BUILD_OUT}
  DEPENDS ${SHADER_SRC}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/shaders ${CMAKE_BINARY_DIR}/shaders
  COMMAND ${SLANGC_EXECUTABLE} ${SHADER_SRC} ${RAY_QUERY_SLANG_FLAGS} -o ${SHADER_OUT}
  COMMAND ${CMAKE_COMMAND} -E copy ${SHADER_OUT} ${SHADER_BUILD_OUT}
  COMMENT "Compiling hardware ray-query example shader"
)
add_custom_target(ray_query_shaders DEPENDS ${SHADER_OUT})
add_dependencies(ray_query ray_query_shaders)

