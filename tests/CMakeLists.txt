# Headless Vulkan tests; lavapipe works without a display.

function(hierro_register_test target)
  target_compile_options(${target} PRIVATE ${HIERRO_WARNINGS})
  add_test(NAME ${target} COMMAND ${target})
  # A successful exit code does not imply valid Vulkan usage: the debug
  # callback logs errors and allows execution to continue.
  set_tests_properties(${target} PROPERTIES
    FAIL_REGULAR_EXPRESSION [=[\[error\].*\[validation\];Validation Error]=])
endfunction()

include(${CMAKE_CURRENT_LIST_DIR}/../cmake/HierroSlang.cmake)

set(HIERRO_TEST_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")

set(HIERRO_MINIMAL_TEST_BUILD TRUE)
foreach(_hierro_module WINDOW UI SCENE2D SCENE AUDIO PHYSICS2D DEBUG_UI)
  if(HIERRO_BUILD_${_hierro_module})
    set(HIERRO_MINIMAL_TEST_BUILD FALSE)
  endif()
endforeach()

# Compiles test shaders with slangc in normal builds. Minimal builds (all
# optional modules off) stage the committed SPIR-V from dist/shaders instead so
# they never invoke slangc.
function(hierro_test_shader name)
  if(NOT HIERRO_MINIMAL_TEST_BUILD)
    hierro_compile_slang(${name} ${ARGN})
    return()
  endif()
  set(_files "${HIERRO_ROOT_DIR}/dist/shaders/${name}.spv")
  if(EXISTS "${HIERRO_ROOT_DIR}/dist/shaders/${name}.bindless.spv")
    list(APPEND _files "${HIERRO_ROOT_DIR}/dist/shaders/${name}.bindless.spv")
  endif()
  add_custom_target(hierro_shader_${name}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${HIERRO_TEST_SHADER_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_files} "${HIERRO_TEST_SHADER_DIR}/"
    VERBATIM)
endfunction()

# Stages shader outputs produced by module subdirectories (which compile into
# their own binary directories and mirror into ${CMAKE_BINARY_DIR}/shaders)
# into the tests working directory. Shared by every test target that needs
# module-provided shaders.
function(hierro_stage_test_shaders target_name)
  cmake_parse_arguments(ARG "" "" "TARGETS;FILES" ${ARGN})
  add_custom_target(${target_name}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${HIERRO_TEST_SHADER_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ARG_FILES} "${HIERRO_TEST_SHADER_DIR}/"
  )
  if(ARG_TARGETS)
    add_dependencies(${target_name} ${ARG_TARGETS})
  endif()
endfunction()

# ---- shader compilation ---------------------------------------------------
# Base shaders compiled in this directory automatically land in
# ${HIERRO_TEST_SHADER_DIR}; only module-provided shaders need staging.
foreach(s fill fill_image buffer_copy life_test mip_read)
  hierro_test_shader(${s}
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${s}.slang
    ENTRIES compMain)
endforeach()
foreach(s geometry depth_preserve sample_to_target)
  hierro_test_shader(${s}
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${s}.slang
    ENTRIES vertMain fragMain)
endforeach()

# Hardware ray-query shaders use a private descriptor layout and push
# constants, so they only need the plain SPIR-V variant.
hierro_test_shader(ray_query
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/ray_query.slang
  ENTRIES compMain
  NO_BINDLESS
  NO_DESCRIPTOR_HEAP
  EXTRA_FLAGS -capability spvRayQueryKHR)

hierro_test_shader(cubemap_test
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/cubemap_test.slang
  ENTRIES compMain
  NO_EMBED)

if(HIERRO_BUILD_SCENE2D)
  hierro_compile_slang(test_material_2d
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/test_material_2d.slang
    ENTRIES vertMain fragMain)
  hierro_compile_slang(compute_canvas_2d
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/compute_canvas_2d.slang
    ENTRIES compMain
    NO_EMBED)
endif()

if(TARGET hierro::app)
  hierro_compile_slang(scene_mesh
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene_mesh.slang
    ENTRIES vertMain fragMain)
  hierro_compile_slang(cubemap_seam_test
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/cubemap_seam_test.slang
    ENTRIES compMain
    NO_EMBED)
endif()

# ---- core (always built, no rendering backend) -----------------------------
add_executable(hierro_test_core
  test_core_main.cpp
  test_app_core.cpp
  test_core_qol.cpp
  test_schedule.cpp
  test_schedule_labels.cpp)
if(TARGET hierro::audio)
  target_link_libraries(hierro_test_core PRIVATE hierro::audio)
  target_compile_definitions(hierro_test_core PRIVATE HIERRO_AUDIO=1)
else()
  target_link_libraries(hierro_test_core PRIVATE hierro::core)
endif()
hierro_register_test(hierro_test_core)

# Macro-suppression verification stays isolated in its own executable.
add_executable(hierro_test_status_macros test_status_macros.cpp)
target_link_libraries(hierro_test_status_macros PRIVATE hierro::core)
target_compile_definitions(hierro_test_status_macros PRIVATE HIERRO_NO_SHORT_MACROS)
hierro_register_test(hierro_test_status_macros)

# ---- render (public API only; links ONLY hierro) ---------------------------
# Must not link hierro::vulkan_native or include VMA: this is the compile-time
# gate for public API Vulkan isolation.
add_executable(hierro_test_render
  test_render_main.cpp
  test_staging.cpp
  test_snapshot.cpp
  test_compute.cpp
  test_graphics.cpp
  test_graph.cpp
  test_preserve.cpp
  test_resize.cpp
  test_life.cpp
  test_resources.cpp
  test_render_primitives.cpp)
target_link_libraries(hierro_test_render PRIVATE hierro)
hierro_register_test(hierro_test_render)
add_dependencies(hierro_test_render
  hierro_shader_fill
  hierro_shader_fill_image
  hierro_shader_buffer_copy
  hierro_shader_life_test
  hierro_shader_mip_read
  hierro_shader_geometry
  hierro_shader_depth_preserve
  hierro_shader_sample_to_target)

# ---- native Vulkan interop (always built) ----------------------------------
add_executable(hierro_test_native_interop
  test_native_interop_main.cpp
  test_native_interop.cpp
  test_ray_query.cpp
  test_resources_native.cpp
  test_external_interop.cpp)
target_link_libraries(hierro_test_native_interop PRIVATE hierro::vulkan_native hierro)
target_include_directories(hierro_test_native_interop PRIVATE ${VulkanMemoryAllocator_SOURCE_DIR}/include)
hierro_register_test(hierro_test_native_interop)
add_dependencies(hierro_test_native_interop
  hierro_shader_ray_query
  hierro_shader_cubemap_test
  hierro_shader_sample_to_target)

# ---- optional module test targets -----------------------------------------
if(HIERRO_BUILD_WINDOW)
  add_executable(hierro_test_window test_window_main.cpp test_app_loop.cpp)
  target_link_libraries(hierro_test_window PRIVATE hierro::window hierro)
  hierro_register_test(hierro_test_window)
endif()

if(HIERRO_BUILD_UI)
  add_executable(hierro_test_ui test_ui_main.cpp test_ui.cpp test_asset_loaders.cpp)
  target_link_libraries(hierro_test_ui PRIVATE hierro::ui)
  hierro_register_test(hierro_test_ui)
  hierro_stage_test_shaders(hierro_stage_ui_test_shaders
    TARGETS hierro_shader_hierro_ui_blur
    FILES
      ${CMAKE_BINARY_DIR}/shaders/hierro_ui_blur.spv
      ${CMAKE_BINARY_DIR}/shaders/hierro_ui_blur.bindless.spv)
  add_dependencies(hierro_test_ui hierro_stage_ui_test_shaders)
endif()

if(HIERRO_BUILD_SCENE2D)
  add_executable(hierro_test_scene2d test_scene2d_main.cpp test_scene2d.cpp)
  target_link_libraries(hierro_test_scene2d PRIVATE hierro::scene2d hierro::ui)
  hierro_register_test(hierro_test_scene2d)
  add_dependencies(hierro_test_scene2d
    hierro_shader_test_material_2d
    hierro_shader_compute_canvas_2d)
  hierro_stage_test_shaders(hierro_stage_scene2d_test_shaders
    TARGETS
      hierro_shader_hierro_sprite_2d
      hierro_shader_hierro_gizmo_2d
      hierro_shader_hierro_post_2d
    FILES
      ${CMAKE_BINARY_DIR}/shaders/hierro_sprite_2d.spv
      ${CMAKE_BINARY_DIR}/shaders/hierro_sprite_2d.bindless.spv
      ${CMAKE_BINARY_DIR}/shaders/hierro_gizmo_2d.spv
      ${CMAKE_BINARY_DIR}/shaders/hierro_gizmo_2d.bindless.spv
      ${CMAKE_BINARY_DIR}/shaders/hierro_post_2d.spv
      ${CMAKE_BINARY_DIR}/shaders/hierro_post_2d.bindless.spv)
  add_dependencies(hierro_test_scene2d hierro_stage_scene2d_test_shaders)
endif()

if(TARGET hierro::physics2d)
  add_executable(hierro_test_physics2d test_physics2d_main.cpp test_physics2d.cpp)
  target_link_libraries(hierro_test_physics2d PRIVATE hierro::physics2d)
  hierro_register_test(hierro_test_physics2d)
endif()

if(TARGET hierro::app)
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
    ${CMAKE_BINARY_DIR}/shaders/cubemap_seam_test.spv
    ${CMAKE_BINARY_DIR}/shaders/cubemap_seam_test.bindless.spv
  )

  set(HIERRO_SCENE_TEST_SHADER_TARGETS
    hierro_shader_scene_mesh
    hierro_shader_cubemap_seam_test
    hierro_shader_hierro_scene_unlit
    hierro_shader_hierro_scene_shadow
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

  # Single shared staging target replacing the previous per-test 8x54 copies.
  hierro_stage_test_shaders(hierro_stage_scene_test_shaders
    TARGETS ${HIERRO_SCENE_TEST_SHADER_TARGETS}
    FILES ${HIERRO_SCENE_TEST_SHADERS})

  add_executable(hierro_test_scene
    test_scene_main.cpp
    test_scene_extract.cpp
    test_animation.cpp
    test_culling.cpp
    test_render_plugins.cpp
    test_picking.cpp
    test_raytrace.cpp
    test_effects3d.cpp
    test_deferred_effects.cpp)
  target_link_libraries(hierro_test_scene PRIVATE hierro::app)
  hierro_register_test(hierro_test_scene)
  add_dependencies(hierro_test_scene hierro_stage_scene_test_shaders)
endif()

add_custom_target(hierro_tests)
add_dependencies(hierro_tests
  hierro_test_core
  hierro_test_status_macros
  hierro_test_render
  hierro_test_native_interop)
foreach(_test_target
  hierro_test_window
  hierro_test_ui
  hierro_test_scene2d
  hierro_test_physics2d
  hierro_test_scene)
  if(TARGET ${_test_target})
    add_dependencies(hierro_tests ${_test_target})
  endif()
endforeach()
