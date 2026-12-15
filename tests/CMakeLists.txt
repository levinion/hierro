# Headless Vulkan tests; lavapipe works without a display.

function(hierro_add_test name)
  add_executable(hierro_test_${name} ${ARGN})
  target_link_libraries(hierro_test_${name} PRIVATE hierro)
  target_compile_options(hierro_test_${name} PRIVATE ${HIERRO_WARNINGS})
  add_test(NAME hierro_test_${name} COMMAND hierro_test_${name})
  # A successful exit code does not imply valid Vulkan usage: the debug
  # callback logs errors and allows execution to continue.
  set_tests_properties(hierro_test_${name} PROPERTIES
    FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])
endfunction()

include(${CMAKE_CURRENT_LIST_DIR}/../cmake/HierroSlang.cmake)

# Shaders are compiled for both binding models:
# heap (<name>.spv) and bindless (<name>.bindless.spv).
foreach(s fill fill_image buffer_copy life_test mip_read)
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

hierro_compile_slang(test_material_2d
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/test_material_2d.slang
  ENTRIES vertMain fragMain)
hierro_compile_slang(sample_to_target
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/sample_to_target.slang
  ENTRIES vertMain fragMain)
hierro_compile_slang(compute_canvas_2d
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/compute_canvas_2d.slang
  ENTRIES compMain
  NO_EMBED)
hierro_compile_slang(cubemap_test
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/cubemap_test.slang
  ENTRIES compMain
  NO_EMBED)
hierro_compile_slang(cubemap_seam_test
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/cubemap_seam_test.slang
  ENTRIES compMain
  NO_EMBED)

add_executable(hierro_test_scene2d test_scene2d.cpp)
target_link_libraries(hierro_test_scene2d PRIVATE hierro::scene2d hierro::ui)
target_compile_options(hierro_test_scene2d PRIVATE ${HIERRO_WARNINGS})
add_test(NAME hierro_test_scene2d COMMAND hierro_test_scene2d)
set_tests_properties(hierro_test_scene2d PROPERTIES
  FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])
add_dependencies(hierro_test_scene2d
  hierro_shader_hierro_sprite_2d
  hierro_shader_hierro_gizmo_2d
  hierro_shader_hierro_post_2d
  hierro_shader_test_material_2d
  hierro_shader_compute_canvas_2d)
add_custom_command(TARGET hierro_test_scene2d POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_BINARY_DIR}/shaders/hierro_sprite_2d.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_sprite_2d.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_gizmo_2d.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_gizmo_2d.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_post_2d.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_post_2d.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/test_material_2d.spv
    ${CMAKE_BINARY_DIR}/shaders/test_material_2d.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/compute_canvas_2d.spv
    ${CMAKE_BINARY_DIR}/shaders/compute_canvas_2d.bindless.spv
    ${CMAKE_CURRENT_BINARY_DIR}/shaders/)

add_executable(hierro_test_ui test_ui.cpp)
target_link_libraries(hierro_test_ui PRIVATE hierro::ui)
target_compile_options(hierro_test_ui PRIVATE ${HIERRO_WARNINGS})
add_test(NAME hierro_test_ui COMMAND hierro_test_ui)
set_tests_properties(hierro_test_ui PROPERTIES
  FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])
add_dependencies(hierro_test_ui hierro_shader_hierro_ui hierro_shader_hierro_ui_blur)
add_custom_command(TARGET hierro_test_ui POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_BINARY_DIR}/shaders/hierro_ui.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_ui.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_ui_blur.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_ui_blur.bindless.spv
    ${CMAKE_CURRENT_BINARY_DIR}/shaders/)

hierro_add_test(staging test_staging.cpp)
hierro_add_test(resources test_resources.cpp)
target_link_libraries(hierro_test_resources PRIVATE hierro::vulkan_native)
target_include_directories(hierro_test_resources PRIVATE ${VulkanMemoryAllocator_SOURCE_DIR}/include)
add_dependencies(hierro_test_resources hierro_shader_cubemap_test)
add_custom_command(TARGET hierro_test_resources POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_BINARY_DIR}/shaders/cubemap_test.spv
    ${CMAKE_BINARY_DIR}/shaders/cubemap_test.bindless.spv
    ${CMAKE_CURRENT_BINARY_DIR}/shaders/)
hierro_add_test(snapshot test_snapshot.cpp)
hierro_add_test(compute test_compute.cpp)
add_dependencies(hierro_test_compute hierro_shader_fill hierro_shader_fill_image hierro_shader_buffer_copy)
hierro_add_test(ray_query test_ray_query.cpp)
target_link_libraries(hierro_test_ray_query PRIVATE hierro::vulkan_native)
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
add_dependencies(hierro_test_graph hierro_shader_geometry hierro_shader_fill_image)
add_custom_command(TARGET hierro_test_graph POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_BINARY_DIR}/shaders/fill_image.spv
    ${CMAKE_BINARY_DIR}/shaders/fill_image.bindless.spv
    ${CMAKE_CURRENT_BINARY_DIR}/shaders/)
hierro_add_test(phase76 test_phase76.cpp)
add_dependencies(hierro_test_phase76 hierro_shader_mip_read)
add_custom_command(TARGET hierro_test_phase76 POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_BINARY_DIR}/shaders/mip_read.spv
    ${CMAKE_BINARY_DIR}/shaders/mip_read.bindless.spv
    ${CMAKE_CURRENT_BINARY_DIR}/shaders/)
hierro_add_test(phase77 test_phase77.cpp)
target_link_libraries(hierro_test_phase77 PRIVATE hierro::vulkan_native)
add_dependencies(hierro_test_phase77 hierro_shader_sample_to_target)
add_custom_command(TARGET hierro_test_phase77 POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_BINARY_DIR}/shaders/sample_to_target.spv
    ${CMAKE_BINARY_DIR}/shaders/sample_to_target.bindless.spv
    ${CMAKE_CURRENT_BINARY_DIR}/shaders/)
hierro_add_test(app_loop test_app_loop.cpp)
target_link_libraries(hierro_test_app_loop PRIVATE hierro::window)

hierro_add_test(schedule test_schedule.cpp)

# hierro::ui already exposes hierro and hierro::core publicly; linking the
# aggregate target as well duplicates libhierro.a on the link line.
add_executable(hierro_test_asset_loaders test_asset_loaders.cpp)
target_link_libraries(hierro_test_asset_loaders PRIVATE hierro::ui)
target_compile_options(hierro_test_asset_loaders PRIVATE ${HIERRO_WARNINGS})
add_test(NAME hierro_test_asset_loaders COMMAND hierro_test_asset_loaders)
set_tests_properties(hierro_test_asset_loaders PROPERTIES
  FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])
hierro_add_test(native_interop test_native_interop.cpp)
target_link_libraries(hierro_test_native_interop PRIVATE hierro::vulkan_native)

# Core-only tests for open schedule labels, lifecycle, and prefixed macros.
add_executable(hierro_test_schedule_labels test_schedule_labels.cpp)
target_link_libraries(hierro_test_schedule_labels PRIVATE hierro::core)
target_compile_options(hierro_test_schedule_labels PRIVATE ${HIERRO_WARNINGS})
add_test(NAME hierro_test_schedule_labels COMMAND hierro_test_schedule_labels)
set_tests_properties(hierro_test_schedule_labels PROPERTIES
  FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])

add_executable(hierro_test_status_macros test_status_macros.cpp)
target_link_libraries(hierro_test_status_macros PRIVATE hierro::core)
target_compile_definitions(hierro_test_status_macros PRIVATE HIERRO_NO_SHORT_MACROS)
target_compile_options(hierro_test_status_macros PRIVATE ${HIERRO_WARNINGS})
add_test(NAME hierro_test_status_macros COMMAND hierro_test_status_macros)
set_tests_properties(hierro_test_status_macros PROPERTIES
  FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])

# Pure core test: no rendering backend.
add_executable(hierro_test_core_qol test_core_qol.cpp)
target_link_libraries(hierro_test_core_qol PRIVATE hierro::core)
target_compile_options(hierro_test_core_qol PRIVATE ${HIERRO_WARNINGS})
add_test(NAME hierro_test_core_qol COMMAND hierro_test_core_qol)
set_tests_properties(hierro_test_core_qol PROPERTIES
  FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])

# Core-only test: no rendering backend; links the optional audio module when present.
add_executable(hierro_test_app_core test_app_core.cpp)
if(TARGET hierro::audio)
  target_link_libraries(hierro_test_app_core PRIVATE hierro::audio)
  target_compile_definitions(hierro_test_app_core PRIVATE HIERRO_AUDIO=1)
else()
  target_link_libraries(hierro_test_app_core PRIVATE hierro::core)
endif()
target_compile_options(hierro_test_app_core PRIVATE ${HIERRO_WARNINGS})
add_test(NAME hierro_test_app_core COMMAND hierro_test_app_core)
set_tests_properties(hierro_test_app_core PROPERTIES
  FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])

if(HIERRO_BUILD_SCENE)
  hierro_compile_slang(scene_mesh
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene_mesh.slang
    ENTRIES vertMain fragMain)

  set(HIERRO_SCENE_TEST_SHADERS
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_mesh.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_mesh.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_unlit.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_unlit.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_cluster_cull.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_cluster_cull.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssr_rt_fallback_sw.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssr_rt_fallback_sw.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssgi_rt_fallback_sw.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssgi_rt_fallback_sw.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_shadow.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_shadow.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_occlusion.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_occlusion.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_gizmo_3d.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_gizmo_3d.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_hiz.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_hiz.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_hiz_cull.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_hiz_cull.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssr_trace.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssr_trace.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssr_denoise.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssr_denoise.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssr_composite.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssr_composite.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssgi_trace.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssgi_trace.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssgi_denoise.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssgi_denoise.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssgi_composite.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ssgi_composite.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_raytrace_sw.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_raytrace_sw.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_raytrace_copy.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_raytrace_copy.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_skybox.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_skybox.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_bloom.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_bloom.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_tonemap.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_tonemap.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_gbuffer.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_gbuffer.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_gtao.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_gtao.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_gtao_blur.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_gtao_blur.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_contact_shadows.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_contact_shadows.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_deferred_lighting.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_deferred_lighting.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_taa.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_taa.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_particle3d.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_particle3d.bindless.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ribbon3d.spv
    ${CMAKE_BINARY_DIR}/shaders/hierro_scene_ribbon3d.bindless.spv
  )

  function(hierro_add_scene_test name source)
    add_executable(hierro_test_${name} ${source})
    target_link_libraries(hierro_test_${name} PRIVATE hierro::app)
    target_compile_options(hierro_test_${name} PRIVATE ${HIERRO_WARNINGS})
    add_test(NAME hierro_test_${name} COMMAND hierro_test_${name})
    set_tests_properties(hierro_test_${name} PROPERTIES
      FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])
    add_dependencies(hierro_test_${name}
      hierro_shader_scene_mesh
      hierro_shader_hierro_scene_unlit
      hierro_shader_hierro_scene_occlusion
      hierro_shader_hierro_gizmo_3d
      hierro_shader_hierro_scene_hiz
      hierro_shader_hierro_scene_hiz_cull
      hierro_shader_hierro_scene_ssr_trace
      hierro_shader_hierro_scene_ssr_denoise
      hierro_shader_hierro_scene_ssr_composite
      hierro_shader_hierro_scene_ssgi_trace
      hierro_shader_hierro_scene_ssgi_denoise
      hierro_shader_hierro_scene_ssgi_composite
      hierro_shader_hierro_scene_raytrace_sw
      hierro_shader_hierro_scene_raytrace_copy
      hierro_shader_hierro_scene_skybox
      hierro_shader_hierro_scene_bloom
      hierro_shader_hierro_scene_tonemap
      hierro_shader_hierro_scene_gbuffer
      hierro_shader_hierro_scene_gtao
      hierro_shader_hierro_scene_gtao_blur
      hierro_shader_hierro_scene_contact_shadows
      hierro_shader_hierro_scene_deferred_lighting
      hierro_shader_hierro_scene_taa
      hierro_shader_hierro_scene_cluster_cull
      hierro_shader_hierro_scene_ssr_rt_fallback_sw
      hierro_shader_hierro_scene_ssgi_rt_fallback_sw
      hierro_shader_hierro_scene_particle3d
      hierro_shader_hierro_scene_ribbon3d)
    add_custom_command(TARGET hierro_test_${name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${HIERRO_SCENE_TEST_SHADERS}
        ${CMAKE_CURRENT_BINARY_DIR}/shaders/)
  endfunction()

  hierro_add_scene_test(scene_extract test_scene_extract.cpp)
  hierro_add_scene_test(animation test_animation.cpp)
  hierro_add_scene_test(culling test_culling.cpp)
  hierro_add_scene_test(render_plugins test_render_plugins.cpp)
  add_dependencies(hierro_test_render_plugins hierro_shader_cubemap_seam_test)
  add_custom_command(TARGET hierro_test_render_plugins POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      ${CMAKE_BINARY_DIR}/shaders/cubemap_seam_test.spv
      ${CMAKE_BINARY_DIR}/shaders/cubemap_seam_test.bindless.spv
      ${CMAKE_CURRENT_BINARY_DIR}/shaders/)
  hierro_add_scene_test(picking test_picking.cpp)
    hierro_add_scene_test(raytrace test_raytrace.cpp)
  hierro_add_scene_test(effects3d test_effects3d.cpp)
  hierro_add_scene_test(deferred_effects test_deferred_effects.cpp)
endif()

if(TARGET hierro::physics2d)
  add_executable(hierro_test_physics2d test_physics2d.cpp)
  target_link_libraries(hierro_test_physics2d PRIVATE hierro::physics2d)
  target_compile_options(hierro_test_physics2d PRIVATE ${HIERRO_WARNINGS})
  add_test(NAME hierro_test_physics2d COMMAND hierro_test_physics2d)
endif()

add_custom_target(hierro_tests)
foreach(test_target
  hierro_test_ui
  hierro_test_staging
  hierro_test_resources
  hierro_test_snapshot
  hierro_test_compute
  hierro_test_ray_query
  hierro_test_life
  hierro_test_resize
  hierro_test_preserve
  hierro_test_graphics
  hierro_test_graph
  hierro_test_phase76
  hierro_test_phase77
  hierro_test_app_loop
  hierro_test_core_qol
  hierro_test_app_core
  hierro_test_schedule
  hierro_test_schedule_labels
  hierro_test_status_macros
  hierro_test_asset_loaders
  hierro_test_native_interop
  hierro_test_scene2d
)
  add_dependencies(hierro_tests ${test_target})
endforeach()
if(HIERRO_BUILD_SCENE)
  add_dependencies(hierro_tests
    hierro_test_scene_extract
    hierro_test_animation
    hierro_test_culling
    hierro_test_render_plugins
    hierro_test_picking
    hierro_test_raytrace
    hierro_test_effects3d
    hierro_test_deferred_effects)
endif()
if(TARGET hierro_test_physics2d)
  add_dependencies(hierro_tests hierro_test_physics2d)
endif()
