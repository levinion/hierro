option(HIERRO_EMBED_DEFAULT_FONT "Embed the open-source default TTF font" ON)

set(HIERRO_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(HIERRO_DEFAULT_FONT_HEADER "${HIERRO_GENERATED_DIR}/hierro_default_font.hpp")
set(HIERRO_DEFAULT_FONT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/fonts/FiraMono-subset.ttf")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HIERRO_DEFAULT_FONT_FILE}")
file(MAKE_DIRECTORY "${HIERRO_GENERATED_DIR}")
execute_process(
  COMMAND ${CMAKE_COMMAND}
    -DEMBED=${HIERRO_EMBED_DEFAULT_FONT}
    -DMODE=header
    -DINPUT_FILE=${HIERRO_DEFAULT_FONT_FILE}
    -DOUTPUT_FILE=${HIERRO_DEFAULT_FONT_HEADER}
    -P ${HIERRO_ROOT_DIR}/cmake/EmbedBinary.cmake
  RESULT_VARIABLE HIERRO_EMBED_FONT_RESULT
)
if(NOT HIERRO_EMBED_FONT_RESULT EQUAL 0)
  message(FATAL_ERROR "failed to generate embedded default font header")
endif()

file(GLOB_RECURSE UI_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(hierro_ui STATIC ${UI_SRC})
add_library(hierro::ui ALIAS hierro_ui)
target_include_directories(hierro_ui PUBLIC ${HIERRO_ROOT_DIR}/src)
target_include_directories(hierro_ui PUBLIC ${HIERRO_GENERATED_DIR})
target_include_directories(hierro_ui PRIVATE ${stb_truetype_SOURCE_DIR})
target_link_libraries(hierro_ui PUBLIC hierro::core hierro)
target_compile_options(hierro_ui PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)

if(HIERRO_ENABLE_PCH)
  target_precompile_headers(hierro_ui PRIVATE
    "<entt/entt.hpp>"
    "<glm/glm.hpp>"
  )
endif()
include(${HIERRO_ROOT_DIR}/cmake/HierroSlang.cmake)
hierro_compile_slang(hierro_ui
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_ui.slang
  ENTRIES vertMain fragMain
  TARGET hierro_ui)
hierro_compile_slang(hierro_ui_blur
  SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_ui_blur.slang
  ENTRIES vertMain fragMain
  TARGET hierro_ui)
hierro_finalize_embedded_shaders(hierro_ui)
