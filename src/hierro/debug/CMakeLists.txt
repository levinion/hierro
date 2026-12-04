file(GLOB_RECURSE DEBUG_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_debug STATIC ${DEBUG_SRC})
add_library(hierro::debug ALIAS hierro_debug)
target_include_directories(hierro_debug PUBLIC ${HIERRO_ROOT_DIR}/src)
target_link_libraries(hierro_debug PUBLIC hierro::ui hierro::scene hierro::window)
target_link_libraries(hierro_debug PRIVATE hierro_imgui)
target_compile_options(hierro_debug PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
