file(GLOB_RECURSE SCENE2D_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_scene2d STATIC ${SCENE2D_SRC})
add_library(hierro::scene2d ALIAS hierro_scene2d)
target_include_directories(hierro_scene2d PUBLIC ${HIERRO_ROOT_DIR}/src)
target_link_libraries(hierro_scene2d PUBLIC hierro::core hierro)
target_compile_options(hierro_scene2d PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)

if(HIERRO_ENABLE_PCH)
  target_precompile_headers(hierro_scene2d PRIVATE
    "<entt/entt.hpp>"
    "<glm/glm.hpp>"
  )
endif()
include(${HIERRO_ROOT_DIR}/cmake/HierroSlang.cmake)
hierro_compile_slang(hierro_sprite_2d
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_sprite_2d.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene2d)
hierro_compile_slang(hierro_gizmo_2d
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_gizmo_2d.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene2d)
hierro_compile_slang(hierro_post_2d
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_post_2d.slang
  ENTRIES vertMain fragMain
  TARGET hierro_scene2d)
hierro_finalize_embedded_shaders(hierro_scene2d)
