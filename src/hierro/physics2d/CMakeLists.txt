file(GLOB_RECURSE PHYSICS2D_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_physics2d STATIC ${PHYSICS2D_SRC})
add_library(hierro::physics2d ALIAS hierro_physics2d)
target_include_directories(hierro_physics2d PUBLIC ${HIERRO_ROOT_DIR}/src)
target_link_libraries(hierro_physics2d
  PUBLIC hierro::core hierro::scene2d
  PRIVATE box2d
)
target_compile_options(hierro_physics2d PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
