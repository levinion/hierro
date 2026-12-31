file(GLOB_RECURSE SCENE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_scene STATIC ${SCENE_SRC})
add_library(hierro::scene ALIAS hierro_scene)
target_include_directories(hierro_scene PUBLIC ${HIERRO_ROOT_DIR}/src)
target_include_directories(hierro_scene PRIVATE ${cgltf_SOURCE_DIR})
target_link_libraries(hierro_scene PUBLIC hierro::core hierro PRIVATE stb_image)
if(TARGET hierro::ipc)
  target_link_libraries(hierro_scene PRIVATE hierro::ipc)
  target_compile_definitions(hierro_scene PRIVATE HIERRO_HAS_IPC=1)
endif()
target_compile_options(hierro_scene PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)

if(HIERRO_ENABLE_PCH)
  target_precompile_headers(hierro_scene PRIVATE
    "<entt/entt.hpp>"
    "<glm/glm.hpp>"
  )
endif()
include(${HIERRO_ROOT_DIR}/cmake/HierroSlang.cmake)
hierro_compile_slang(hierro_scene_mesh
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_mesh.slang
  ENTRIES vertMain fragMain fragMaskMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_pbr.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_lights.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_skinning.slang)
hierro_compile_slang(hierro_scene_unlit
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_unlit.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_cluster_cull
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_cluster_cull.slang
  ENTRIES compMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_lights.slang)
hierro_compile_slang(hierro_scene_skybox
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_skybox.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang)
hierro_compile_slang(hierro_scene_shadow
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_shadow.slang
  ENTRIES vertMain fragMaskMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_skinning.slang)
hierro_compile_slang(hierro_scene_occlusion
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_occlusion.slang
  ENTRIES vertMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_particle3d
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_particle3d.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_ribbon3d
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_ribbon3d.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_gizmo_3d
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_gizmo_3d.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_gbuffer
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_gbuffer.slang
  ENTRIES vertMain fragMain fragMaskMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_skinning.slang)
hierro_compile_slang(hierro_scene_gtao
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_gtao.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang)
hierro_compile_slang(hierro_scene_gtao_blur
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_gtao_blur.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_filter.slang)
hierro_compile_slang(hierro_scene_contact_shadows
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_contact_shadows.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang)
hierro_compile_slang(hierro_scene_deferred_lighting
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_deferred_lighting.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_pbr.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_lights.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang)
hierro_compile_slang(hierro_scene_taa
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_taa.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang)
hierro_compile_slang(hierro_scene_bloom
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_bloom.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang)
hierro_compile_slang(hierro_scene_tonemap
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_tonemap.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang)
hierro_compile_slang(hierro_scene_hiz
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_hiz.slang
  ENTRIES buildMain downsampleMain
  TARGET hierro_scene
  DEPENDS ${HIERRO_ROOT_DIR}/src/hierro/render/shaders/bindless.slang)
hierro_compile_slang(hierro_scene_hiz_cull
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_hiz_cull.slang
  ENTRIES compMain resetMain
  TARGET hierro_scene
  DEPENDS ${HIERRO_ROOT_DIR}/src/hierro/render/shaders/bindless.slang)
foreach(ss_pass ssr ssgi)
  hierro_compile_slang(hierro_scene_${ss_pass}_trace
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_${ss_pass}_trace.slang
    ENTRIES vertMain fragMain
    TARGET hierro_scene
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_ss_trace_common.slang)
  hierro_compile_slang(hierro_scene_${ss_pass}_composite
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_${ss_pass}_composite.slang
    ENTRIES vertMain fragMain
    TARGET hierro_scene
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang)
endforeach()
hierro_compile_slang(hierro_scene_svgf_temporal
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_svgf_temporal.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_filter.slang)
hierro_compile_slang(hierro_scene_svgf_atrous
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_svgf_atrous.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_screen.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_filter.slang)
foreach(ss_fallback ssr ssgi)
  hierro_compile_slang(hierro_scene_${ss_fallback}_rt_fallback_sw
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_${ss_fallback}_rt_fallback_sw.slang
    ENTRIES compMain
    TARGET hierro_scene
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_fallback_common.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_types.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_sw_trace.slang)
endforeach()
hierro_compile_slang(hierro_scene_raytrace_sw
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_raytrace_sw.slang
  ENTRIES compMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_raytrace_common.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_lights.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_types.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_sw_trace.slang)
hierro_compile_slang(hierro_scene_raytrace_copy
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_raytrace_copy.slang
  ENTRIES compMain
  TARGET hierro_scene)
option(HIERRO_ENABLE_HW_RAYTRACE_SHADERS "Compile VK_KHR_ray_query path-tracing shaders" OFF)
if(NOT APPLE)
  set(HIERRO_ENABLE_HW_RAYTRACE_SHADERS ON CACHE BOOL "Compile VK_KHR_ray_query path-tracing shaders")
endif()
if(HIERRO_ENABLE_HW_RAYTRACE_SHADERS)
  hierro_compile_slang(hierro_scene_raytrace_hw
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_raytrace_hw.slang
    ENTRIES compMain
    TARGET hierro_scene
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_raytrace_common.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_lights.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_types.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_hw_trace.slang ${HIERRO_ROOT_DIR}/src/hierro/render/shaders/bindless_rt.slang
    EXTRA_FLAGS -capability SPV_KHR_ray_query)
  foreach(ss_fallback ssr ssgi)
    hierro_compile_slang(hierro_scene_${ss_fallback}_rt_fallback_hw
      SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_${ss_fallback}_rt_fallback_hw.slang
      ENTRIES compMain
      TARGET hierro_scene
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_fallback_common.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_types.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_rt_hw_trace.slang ${HIERRO_ROOT_DIR}/src/hierro/render/shaders/bindless_rt.slang
      EXTRA_FLAGS -capability SPV_KHR_ray_query)
  endforeach()
endif()
hierro_finalize_embedded_shaders(hierro_scene)
