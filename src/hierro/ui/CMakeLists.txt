option(HIERRO_EMBED_DEFAULT_FONT "Embed the open-source default TTF font" ON)

set(HIERRO_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(HIERRO_DEFAULT_FONT_HEADER "${HIERRO_GENERATED_DIR}/hierro_default_font.hpp")
set(HIERRO_DEFAULT_FONT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/fonts/FiraMono-subset.ttf")
file(MAKE_DIRECTORY "${HIERRO_GENERATED_DIR}")

set(_font_header "#pragma once\n")
string(APPEND _font_header "#include <cstddef>\n")
string(APPEND _font_header "#include <cstdint>\n\n")
string(APPEND _font_header "namespace hierro::ui {\n")
if(HIERRO_EMBED_DEFAULT_FONT)
  set(_font_literal "${HIERRO_DEFAULT_FONT_FILE}")
  string(REPLACE "\\" "\\\\" _font_literal "${_font_literal}")
  string(REPLACE "\"" "\\\"" _font_literal "${_font_literal}")
  string(APPEND _font_header "inline constexpr uint8_t kEmbeddedDefaultFont[] = {\n")
  string(APPEND _font_header "#embed \"${_font_literal}\"\n")
  string(APPEND _font_header "};\n")
  string(APPEND _font_header "inline constexpr size_t kEmbeddedDefaultFontSize = sizeof(kEmbeddedDefaultFont);\n")
else()
  string(APPEND _font_header "inline constexpr uint8_t kEmbeddedDefaultFont[1] = { 0u };\n")
  string(APPEND _font_header "inline constexpr size_t kEmbeddedDefaultFontSize = 0u;\n")
endif()
string(APPEND _font_header "} // namespace hierro::ui\n")

set(_existing_font_header "")
if(EXISTS "${HIERRO_DEFAULT_FONT_HEADER}")
  file(READ "${HIERRO_DEFAULT_FONT_HEADER}" _existing_font_header)
endif()
if(NOT "${_existing_font_header}" STREQUAL "${_font_header}")
  file(WRITE "${HIERRO_DEFAULT_FONT_HEADER}" "${_font_header}")
endif()

file(GLOB_RECURSE UI_CORE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
list(REMOVE_ITEM UI_CORE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/ui_render_plugin.cpp)
add_library(hierro_ui_core STATIC ${UI_CORE_SRC})
add_library(hierro::ui_core ALIAS hierro_ui_core)
target_include_directories(hierro_ui_core PUBLIC ${HIERRO_ROOT_DIR}/src)
target_include_directories(hierro_ui_core PUBLIC ${HIERRO_GENERATED_DIR})
target_include_directories(hierro_ui_core PRIVATE ${stb_truetype_SOURCE_DIR})
target_link_libraries(hierro_ui_core PUBLIC hierro::core hierro)
target_compile_options(hierro_ui_core PRIVATE
  ${HIERRO_WARNINGS}
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-fno-exceptions>
)

if(HIERRO_ENABLE_PCH)
  target_precompile_headers(hierro_ui_core PRIVATE
    "<entt/entt.hpp>"
    "<glm/glm.hpp>"
  )
endif()

if(HIERRO_BUILD_UI)
  add_library(hierro_ui STATIC ${CMAKE_CURRENT_SOURCE_DIR}/ui_render_plugin.cpp)
  add_library(hierro::ui ALIAS hierro_ui)
  target_link_libraries(hierro_ui PUBLIC hierro::ui_core)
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
  hierro_compile_slang(hierro_ui_blur
    SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hierro_ui_blur.slang
    ENTRIES vertMain fragMain
    TARGET hierro_ui)
  hierro_finalize_embedded_shaders(hierro_ui)
endif()
