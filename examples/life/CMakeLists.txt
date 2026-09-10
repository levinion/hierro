cmake_minimum_required(VERSION 3.10)
project(life CXX)

# match the engine: public headers use std::expected (C++23+)
set(CMAKE_CXX_STANDARD 26)

# standalone: pull in the hierro lib when not added by a parent project
if(NOT TARGET hierro)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

# Windowing (GLFW) is engine-internal in libhierro — no per-example
# backend sources or windowing deps here (glfw3 comes transitively).
add_executable(life main.cpp)
target_link_libraries(life PRIVATE hierro)
target_include_directories(life PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
target_compile_definitions(life PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)

# shaders: life is compute (compMain), display is graphics (vert/fragMain)
find_program(SLANGC_EXECUTABLE slangc HINTS /opt/shader-slang-bin/bin /usr/local/bin NO_DEFAULT_PATH)
find_program(SLANGC_EXECUTABLE_FALLBACK slangc)
if(NOT SLANGC_EXECUTABLE AND SLANGC_EXECUTABLE_FALLBACK)
  set(SLANGC_EXECUTABLE ${SLANGC_EXECUTABLE_FALLBACK})
endif()
set(SLANG_GRAPHICS_FLAGS
  "-target;spirv;-profile;spirv_1_6;-g;-capability;spvDescriptorHeapEXT;-capability;SPV_KHR_untyped_pointers;-capability;SPV_KHR_physical_storage_buffer;-emit-spirv-directly;-fvk-use-entrypoint-name;-entry;vertMain;-entry;fragMain")
set(SLANG_COMPUTE_FLAGS
  "-target;spirv;-profile;spirv_1_6;-g;-capability;spvDescriptorHeapEXT;-capability;SPV_KHR_untyped_pointers;-capability;SPV_KHR_physical_storage_buffer;-emit-spirv-directly;-fvk-use-entrypoint-name;-entry;compMain")
if(SLANGC_EXECUTABLE)
  get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
  set(LIFE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/life.slang)
  set(DISPLAY_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/display.slang)
  set(LIFE_OUT ${ROOT_DIR}/dist/shaders/life.spv)
  set(DISPLAY_OUT ${ROOT_DIR}/dist/shaders/display.spv)
  set(LIFE_BUILD_OUT ${CMAKE_BINARY_DIR}/shaders/life.spv)
  set(DISPLAY_BUILD_OUT ${CMAKE_BINARY_DIR}/shaders/display.spv)
  add_custom_command(OUTPUT ${LIFE_OUT} ${LIFE_BUILD_OUT}
    DEPENDS ${LIFE_SRC}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/shaders
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/shaders
    COMMAND ${SLANGC_EXECUTABLE} ${LIFE_SRC} ${SLANG_COMPUTE_FLAGS} -o ${LIFE_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${LIFE_OUT} ${LIFE_BUILD_OUT}
    COMMENT "Compiling life compute shader"
  )
  add_custom_command(OUTPUT ${DISPLAY_OUT} ${DISPLAY_BUILD_OUT}
    DEPENDS ${DISPLAY_SRC}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/shaders
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/shaders
    COMMAND ${SLANGC_EXECUTABLE} ${DISPLAY_SRC} ${SLANG_GRAPHICS_FLAGS} -o ${DISPLAY_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${DISPLAY_OUT} ${DISPLAY_BUILD_OUT}
    COMMENT "Compiling life display shader"
  )
  add_custom_target(life_shaders DEPENDS ${LIFE_OUT} ${DISPLAY_OUT})
  add_dependencies(life life_shaders)
endif()
