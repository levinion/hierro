# deferred
cmake_minimum_required(VERSION 3.10)

if(NOT TARGET hierro)
  set(HIERRO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_BINARY_DIR}/hierro_lib)
endif()

add_executable(deferred main.cpp)
target_link_libraries(deferred PRIVATE hierro)
target_include_directories(deferred PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
target_compile_definitions(deferred PRIVATE
  VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)

find_program(SLANGC_EXECUTABLE slangc)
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
    COMMAND ${SLANGC_EXECUTABLE} ${GBUF_SRC} -target spirv -profile spirv_1_6 -g -capability spvDescriptorHeapEXT -capability SPV_KHR_untyped_pointers -emit-spirv-directly -fvk-use-entrypoint-name -entry vertMain -entry fragMain -o ${GBUF_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy ${GBUF_OUT} ${GBUF_BUILD}
    COMMENT "Compiling deferred gbuffer"
  )
  add_custom_command(OUTPUT ${LIGHT_OUT} ${LIGHT_BUILD}
    DEPENDS ${LIGHT_SRC}
    COMMAND ${SLANGC_EXECUTABLE} ${LIGHT_SRC} -target spirv -profile spirv_1_6 -g -capability spvDescriptorHeapEXT -capability SPV_KHR_untyped_pointers -emit-spirv-directly -fvk-use-entrypoint-name -entry vertMain -entry fragMain -o ${LIGHT_OUT}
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
