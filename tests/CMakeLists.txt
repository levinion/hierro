# Headless Vulkan tests; lavapipe works without a display or OpenEXR.

function(hierro_add_test name)
  add_executable(hierro_test_${name} ${ARGN})
  target_link_libraries(hierro_test_${name} PRIVATE hierro)
  target_compile_options(hierro_test_${name} PRIVATE ${HIERRO_WARNINGS})
  target_compile_definitions(hierro_test_${name} PRIVATE
    VULKAN_HPP_NO_EXCEPTIONS GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_ENABLE_EXPERIMENTAL GLFW_INCLUDE_VULKAN SPDLOG_NO_EXCEPTIONS)
  add_test(NAME hierro_test_${name} COMMAND hierro_test_${name})
  # A successful exit code does not imply valid Vulkan usage: the debug
  # callback logs errors and allows execution to continue.
  set_tests_properties(hierro_test_${name} PROPERTIES
    FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])
endfunction()

include(${CMAKE_CURRENT_LIST_DIR}/../cmake/HierroSlang.cmake)

# Every shader using the common bindless descriptors is compiled twice:
# heap (<name>.spv) and bindless (<name>.bindless.spv).
foreach(s fill fill_image life_test mip_read)
  hierro_compile_slang(${s}
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${s}.slang
    ENTRIES compMain)
endforeach()
foreach(s geometry depth_preserve)
  hierro_compile_slang(${s}
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${s}.slang
    ENTRIES vertMain fragMain)
endforeach()

# Hardware ray-query shaders use a private descriptor layout and push
# constants, so they only need the plain SPIR-V variant.
hierro_compile_slang(ray_query
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/ray_query.slang
  ENTRIES compMain
  NO_BINDLESS
  NO_DESCRIPTOR_HEAP
  EXTRA_FLAGS -capability spvRayQueryKHR)

hierro_add_test(staging test_staging.cpp)
hierro_add_test(snapshot test_snapshot.cpp)
hierro_add_test(compute test_compute.cpp)
add_dependencies(hierro_test_compute hierro_shader_fill hierro_shader_fill_image)
hierro_add_test(ray_query test_ray_query.cpp)
add_dependencies(hierro_test_ray_query hierro_shader_ray_query)
hierro_add_test(life test_life.cpp)
add_dependencies(hierro_test_life hierro_shader_life_test hierro_shader_mip_read)
hierro_add_test(resize test_resize.cpp)
add_dependencies(hierro_test_resize hierro_shader_fill_image)
hierro_add_test(preserve test_preserve.cpp)
add_dependencies(hierro_test_preserve hierro_shader_depth_preserve)
hierro_add_test(graphics test_graphics.cpp)
add_dependencies(hierro_test_graphics hierro_shader_geometry)
hierro_add_test(graph test_graph.cpp)
hierro_add_test(app_loop test_app_loop.cpp)
