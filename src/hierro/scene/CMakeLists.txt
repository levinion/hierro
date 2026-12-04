file(GLOB_RECURSE SCENE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_scene STATIC ${SCENE_SRC})
add_library(hierro::scene ALIAS hierro_scene)
target_include_directories(hierro_scene PUBLIC ${HIERRO_ROOT_DIR}/src)
target_include_directories(hierro_scene PRIVATE ${cgltf_SOURCE_DIR})
target_link_libraries(hierro_scene PUBLIC hierro::core hierro hierro::window)
target_compile_options(hierro_scene PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
include(${HIERRO_ROOT_DIR}/cmake/HierroSlang.cmake)
hierro_compile_slang(hierro_scene_mesh
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_mesh.slang
  ENTRIES vertMain fragMain fragMaskMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_sky.slang ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_pbr.slang)
hierro_compile_slang(hierro_scene_skybox
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_skybox.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_sky.slang)
hierro_compile_slang(hierro_scene_shadow
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_shadow.slang
  ENTRIES vertMain fragMaskMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_occlusion
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_occlusion.slang
  ENTRIES vertMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_gbuffer
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_gbuffer.slang
  ENTRIES vertMain fragMain fragMaskMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_deferred_lighting
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_deferred_lighting.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_pbr.slang)
hierro_compile_slang(hierro_scene_taa
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_taa.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_bloom
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_bloom.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_tonemap
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_tonemap.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_sky.slang)
hierro_compile_slang(hierro_scene_hiz
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_hiz.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_ssrt_trace
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_ssrt_trace.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_ssrt_denoise
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_ssrt_denoise.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
hierro_compile_slang(hierro_scene_ssrt_composite
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_scene_ssrt_composite.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene)
