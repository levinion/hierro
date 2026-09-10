cmake_minimum_required(VERSION 3.10)
project(offscreen CXX)

# match the engine: public headers use std::expected (C++23+)
set(CMAKE_CXX_STANDARD 26)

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

# shader (same source as ../forward)
find_program(SLANGC_EXECUTABLE slangc HINTS /opt/shader-slang-bin/bin /usr/local/bin NO_DEFAULT_PATH)
find_program(SLANGC_EXECUTABLE_FALLBACK slangc)
if(NOT SLANGC_EXECUTABLE AND SLANGC_EXECUTABLE_FALLBACK)
  set(SLANGC_EXECUTABLE ${SLANGC_EXECUTABLE_FALLBACK})
endif()
set(SLANG_FLAGS
  "-target;spirv;-profile;spirv_1_6;-g;-capability;spvDescriptorHeapEXT;-capability;SPV_KHR_untyped_pointers;-capability;SPV_KHR_physical_storage_buffer;-emit-spirv-directly;-fvk-use-entrypoint-name;-entry;vertMain;-entry;fragMain")
if(SLANGC_EXECUTABLE)
  get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
  set(SHADER_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/shader.slang)
  set(SHADER_OUT ${ROOT_DIR}/dist/shaders/shader.spv)
  set(SHADER_BUILD_OUT ${CMAKE_BINARY_DIR}/shaders/shader.spv)
  add_custom_command(OUTPUT ${SHADER_OUT} ${SHADER_BUILD_OUT}
    DEPENDS ${SHADER_SRC}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/shaders
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/shaders
    COMMAND ${SLANGC_EXECUTABLE} ${SHADER_SRC} ${SLANG_FLAGS} -o ${SHADER_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${SHADER_OUT} ${SHADER_BUILD_OUT}
    COMMENT "Compiling offscreen shader"
  )
  add_custom_target(offscreen_shaders DEPENDS ${SHADER_OUT})
  add_dependencies(offscreen offscreen_shaders)
endif()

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
