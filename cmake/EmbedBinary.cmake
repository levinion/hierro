if(NOT DEFINED INPUT_FILE OR NOT DEFINED OUTPUT_FILE)
  message(FATAL_ERROR "EmbedBinary.cmake requires INPUT_FILE and OUTPUT_FILE")
endif()

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

if(DEFINED EMBED AND EMBED AND EXISTS "${INPUT_FILE}")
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
