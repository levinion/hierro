#include "hierro/render/app/render_resolution.hpp"
#include <cctype>
#include <charconv>

namespace hierro {
namespace {
  std::string_view trim(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())) != 0) {
      value.remove_prefix(1);
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())) != 0) {
      value.remove_suffix(1);
    }
    return value;
  }

  bool equals_native(std::string_view value) {
    constexpr std::string_view kNative = "native";
    if (value.size() != kNative.size()) {
      return false;
    }
    for (size_t i = 0; i < value.size(); ++i) {
      if (
        std::tolower(static_cast<unsigned char>(value[i]))
        != static_cast<int>(kNative[i])
      ) {
        return false;
      }
    }
    return true;
  }

  bool parse_positive(std::string_view value, uint32_t& out) {
    if (value.empty()) {
      return false;
    }
    uint32_t parsed = 0;
    const auto result = std::from_chars(
      value.data(),
      value.data() + value.size(),
      parsed
    );
    if (result.ec != std::errc {} || result.ptr != value.data() + value.size() || parsed == 0) {
      return false;
    }
    out = parsed;
    return true;
  }
} // namespace

RenderResolutionParseResult parse_render_resolution(std::string_view value) {
  value = trim(value);
  if (value.empty()) {
    return {};
  }
  if (equals_native(value)) {
    return RenderResolutionParseResult { true, std::nullopt };
  }
  const size_t separator = value.find_first_of("xX");
  if (
    separator == std::string_view::npos || separator == 0 || separator + 1 >= value.size()
    || value.find_first_of("xX", separator + 1) != std::string_view::npos
  ) {
    return {};
  }
  uint32_t width = 0;
  uint32_t height = 0;
  if (
    !parse_positive(value.substr(0, separator), width)
    || !parse_positive(value.substr(separator + 1), height)
  ) {
    return {};
  }
  return RenderResolutionParseResult {
    true,
    Extent2D { width, height },
  };
}

} // namespace hierro
