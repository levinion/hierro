cmake_minimum_required(VERSION 3.10)
project(deferred CXX)

# match the engine: public headers use std::expected (C++23+)
set(CMAKE_CXX_STANDARD 26)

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

find_program(SLANGC_EXECUTABLE slangc HINTS /opt/shader-slang-bin/bin /usr/local/bin NO_DEFAULT_PATH)
find_program(SLANGC_EXECUTABLE_FALLBACK slangc)
if(NOT SLANGC_EXECUTABLE AND SLANGC_EXECUTABLE_FALLBACK)
  set(SLANGC_EXECUTABLE ${SLANGC_EXECUTABLE_FALLBACK})
endif()
set(SLANG_FLAGS
  "-target;spirv;-profile;spirv_1_6;-g;-capability;spvDescriptorHeapEXT;-capability;SPV_KHR_untyped_pointers;-capability;SPV_KHR_physical_storage_buffer;-emit-spirv-directly;-fvk-use-entrypoint-name;-entry;vertMain;-entry;fragMain")
if(SLANGC_EXECUTABLE)
  get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
  set(GBUF_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/gbuffer.slang)
  set(LIGHT_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/lighting.slang)
  set(GBUF_OUT ${ROOT_DIR}/dist/shaders/gbuffer.spv)
  set(LIGHT_OUT ${ROOT_DIR}/dist/shaders/lighting.spv)
  set(GBUF_BUILD ${CMAKE_BINARY_DIR}/shaders/gbuffer.spv)
  set(LIGHT_BUILD ${CMAKE_BINARY_DIR}/shaders/lighting.spv)
  add_custom_command(OUTPUT ${GBUF_OUT} ${GBUF_BUILD}
    DEPENDS ${GBUF_SRC}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/shaders
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/shaders
    COMMAND ${SLANGC_EXECUTABLE} ${GBUF_SRC} ${SLANG_FLAGS} -o ${GBUF_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${GBUF_OUT} ${GBUF_BUILD}
    COMMENT "Compiling deferred gbuffer"
  )
  add_custom_command(OUTPUT ${LIGHT_OUT} ${LIGHT_BUILD}
    DEPENDS ${LIGHT_SRC}
    COMMAND ${SLANGC_EXECUTABLE} ${LIGHT_SRC} ${SLANG_FLAGS} -o ${LIGHT_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${LIGHT_OUT} ${LIGHT_BUILD}
    COMMENT "Compiling deferred lighting"
  )
  add_custom_target(deferred_shaders DEPENDS ${GBUF_OUT} ${LIGHT_OUT})
  add_dependencies(deferred deferred_shaders)
endif()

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
