# single_pass
cmake_minimum_required(VERSION 3.10)

if(NOT TARGET hierro)
  set(HIERRO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(single_pass main.cpp)
target_link_libraries(single_pass PRIVATE hierro)
target_include_directories(single_pass PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
target_compile_definitions(single_pass PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)

# shader
find_program(SLANGC_EXECUTABLE slangc)
if(SLANGC_EXECUTABLE)
  get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
  set(SHADER_SRC ${CMAKE_CURRENT_SOURCE_DIR}/shaders/shader.slang)
  set(SHADER_OUT ${ROOT_DIR}/dist/shaders/shader.spv)
  set(SHADER_BUILD_OUT ${CMAKE_BINARY_DIR}/shaders/shader.spv)
  add_custom_command(OUTPUT ${SHADER_OUT} ${SHADER_BUILD_OUT}
    DEPENDS ${SHADER_SRC}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/shaders
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/shaders
    COMMAND ${SLANGC_EXECUTABLE} ${SHADER_SRC} -target spirv -profile spirv_1_6 -g -capability spvDescriptorHeapEXT -capability SPV_KHR_untyped_pointers -emit-spirv-directly -fvk-use-entrypoint-name -entry vertMain -entry fragMain -o ${SHADER_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${SHADER_OUT} ${SHADER_BUILD_OUT}
    COMMENT "Compiling single_pass shader"
  )
  add_custom_target(single_pass_shaders DEPENDS ${SHADER_OUT})
  add_dependencies(single_pass single_pass_shaders)
endif()

# assets
get_filename_component(ROOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
add_custom_target(single_pass_assets ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory ${ROOT_DIR}/dist/models ${ROOT_DIR}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/models ${ROOT_DIR}/dist/models
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures ${ROOT_DIR}/dist/textures
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/models ${CMAKE_BINARY_DIR}/textures
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/models ${CMAKE_BINARY_DIR}/models
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/../assets/textures ${CMAKE_BINARY_DIR}/textures
)
add_dependencies(single_pass single_pass_assets)
