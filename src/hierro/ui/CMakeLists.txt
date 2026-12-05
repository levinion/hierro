file(GLOB_RECURSE UI_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_ui STATIC ${UI_SRC})
add_library(hierro::ui ALIAS hierro_ui)
target_include_directories(hierro_ui PUBLIC ${HIERRO_ROOT_DIR}/src)
target_include_directories(hierro_ui PRIVATE ${stb_truetype_SOURCE_DIR})
target_link_libraries(hierro_ui PUBLIC hierro::core hierro)
target_compile_options(hierro_ui PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)
include(${HIERRO_ROOT_DIR}/cmake/HierroSlang.cmake)
hierro_compile_slang(hierro_ui
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_ui.slang
  ENTRIES vertMain fragMain
  TARGET hierro_ui)
hierro_compile_slang(hierro_ui_blur
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_ui_blur.slang
  ENTRIES vertMain fragMain
  TARGET hierro_ui)
