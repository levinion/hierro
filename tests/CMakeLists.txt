# Unit tests link hierro (no OpenEXR). The canvas layer (incl.
# GLFW-windowed) is engine-internal, but these tests exercise headless
# paths only — no display needed (windowed run() needs one and is covered
# by examples). Headless Vulkan is required to run them (works on
# lavapipe, no window).

function(hierro_add_test name)
  add_executable(hierro_test_${name} ${ARGN})
  target_link_libraries(hierro_test_${name} PRIVATE hierro)
  target_compile_options(hierro_test_${name} PRIVATE ${HIERRO_WARNINGS})
  target_compile_definitions(hierro_test_${name} PRIVATE
    VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)
  add_test(NAME hierro_test_${name} COMMAND hierro_test_${name})
endfunction()

# Test shaders: slangc is required (same toolchain as examples).
find_program(
  SLANGC_EXECUTABLE
  slangc
  HINTS
  /opt/shader-slang-bin/bin
  /usr/local/bin
)
if(NOT SLANGC_EXECUTABLE)
  message(FATAL_ERROR "slangc not found (required to build test shaders)")
endif()
set(COMPUTE_SLANG_FLAGS
  "-target;spirv;-profile;spirv_1_6;-g;-capability;spvDescriptorHeapEXT;-capability;SPV_KHR_untyped_pointers;-capability;SPV_KHR_physical_storage_buffer;-emit-spirv-directly;-fvk-use-entrypoint-name;-entry;compMain")
foreach(s fill fill_image life_test)
  add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/shaders/${s}.spv
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${s}.slang
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
    COMMAND ${SLANGC_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${s}.slang ${COMPUTE_SLANG_FLAGS} -o ${CMAKE_CURRENT_BINARY_DIR}/shaders/${s}.spv
    COMMENT "Compiling compute test shader ${s}"
  )
endforeach()

# Graphics smoke test: same slang toolchain, graphics entries
# (vertMain/fragMain) instead of compute (compMain).
set(GRAPHICS_SLANG_FLAGS
  "-target;spirv;-profile;spirv_1_6;-g;-capability;spvDescriptorHeapEXT;-capability;SPV_KHR_untyped_pointers;-capability;SPV_KHR_physical_storage_buffer;-emit-spirv-directly;-fvk-use-entrypoint-name;-entry;vertMain;-entry;fragMain")
add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/shaders/flat.spv
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/flat.slang
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
  COMMAND ${SLANGC_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/flat.slang ${GRAPHICS_SLANG_FLAGS} -o ${CMAKE_CURRENT_BINARY_DIR}/shaders/flat.spv
  COMMENT "Compiling graphics test shader flat"
)

hierro_add_test(snapshot test_snapshot.cpp)
hierro_add_test(compute test_compute.cpp
  ${CMAKE_CURRENT_BINARY_DIR}/shaders/fill.spv
  ${CMAKE_CURRENT_BINARY_DIR}/shaders/fill_image.spv)
hierro_add_test(life test_life.cpp ${CMAKE_CURRENT_BINARY_DIR}/shaders/life_test.spv)
hierro_add_test(resize test_resize.cpp ${CMAKE_CURRENT_BINARY_DIR}/shaders/fill_image.spv)
hierro_add_test(preserve test_preserve.cpp)
hierro_add_test(graphics test_graphics.cpp ${CMAKE_CURRENT_BINARY_DIR}/shaders/flat.spv)
hierro_add_test(app_loop test_app_loop.cpp)
