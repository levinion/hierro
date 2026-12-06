if(NOT DEFINED INPUT_FILE OR NOT DEFINED OUTPUT_FILE)
  message(FATAL_ERROR "EmbedBinary.cmake requires INPUT_FILE and OUTPUT_FILE")
endif()

if(NOT DEFINED MODE)
  set(MODE "header")
endif()

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

if(MODE STREQUAL "shader")
  if(NOT DEFINED FUNCTION OR NOT DEFINED LOGICAL_PATH)
    message(FATAL_ERROR "EmbedBinary.cmake shader mode requires FUNCTION and LOGICAL_PATH")
  endif()
  if(NOT EXISTS "${INPUT_FILE}")
    message(FATAL_ERROR "EmbedBinary.cmake: missing shader ${INPUT_FILE}")
  endif()
  file(READ "${INPUT_FILE}" hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
  file(WRITE "${OUTPUT_FILE}" [=[#include "hierro/render/embedded_shaders.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace hierro::detail {
void ]=])
  file(APPEND "${OUTPUT_FILE}" "${FUNCTION}")
  file(APPEND "${OUTPUT_FILE}" [=[() {
  static constexpr uint8_t kEmbeddedShader[] = {
]=])
  file(APPEND "${OUTPUT_FILE}" "${bytes}")
  file(APPEND "${OUTPUT_FILE}" [=[  };
  hierro::register_embedded_shader(
    "]=])
  file(APPEND "${OUTPUT_FILE}" "${LOGICAL_PATH}")
  file(APPEND "${OUTPUT_FILE}" [=[",
    std::span<const uint8_t>(kEmbeddedShader, sizeof(kEmbeddedShader))
  );
}
} // namespace hierro::detail
]=])
elseif(DEFINED EMBED AND EMBED AND EXISTS "${INPUT_FILE}")
  file(READ "${INPUT_FILE}" hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
  file(WRITE "${OUTPUT_FILE}" [=[#pragma once
#include <cstddef>
#include <cstdint>

namespace hierro::ui {
inline constexpr uint8_t kEmbeddedDefaultFont[] = {
]=])
  file(APPEND "${OUTPUT_FILE}" "${bytes}")
  file(APPEND "${OUTPUT_FILE}" [=[
};
inline constexpr size_t kEmbeddedDefaultFontSize = sizeof(kEmbeddedDefaultFont);
} // namespace hierro::ui
]=])
else()
  file(WRITE "${OUTPUT_FILE}" [=[#pragma once
#include <cstddef>
#include <cstdint>

namespace hierro::ui {
inline constexpr uint8_t kEmbeddedDefaultFont[1] = { 0u };
inline constexpr size_t kEmbeddedDefaultFontSize = 0u;
} // namespace hierro::ui
]=])
endif()
