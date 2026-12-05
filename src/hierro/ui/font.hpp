#pragma once

#include "hierro/core/handle.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <vector>
#include <glm/glm.hpp>

namespace hierro {

class ResourceManager;

struct FontGlyph {
  glm::vec2 uv_min { 0.f };
  glm::vec2 uv_max { 0.f };
  glm::vec2 size { 0.f };
  glm::vec2 bearing { 0.f };
  float advance = 0.f;
};

struct TextGlyph {
  FontGlyph glyph;
  glm::vec2 position { 0.f };
};

struct TextLayout {
  std::vector<TextGlyph> glyphs;
  glm::vec2 size { 0.f };
};

// Decodes UTF-8 into Unicode scalar values. Invalid sequences are replaced by
// U+FFFD and consume one byte, so malformed input never stalls or throws.
std::vector<uint32_t> decode_utf8(std::string_view utf8);

class FontAtlas {
public:
  FontAtlas();
  FontAtlas(const FontAtlas&) = default;
  FontAtlas(FontAtlas&&) noexcept = default;
  FontAtlas& operator=(const FontAtlas&) = default;
  FontAtlas& operator=(FontAtlas&&) noexcept = default;
  ~FontAtlas();

  static hierro::StatusOr<FontAtlas> load_from_file(
    ResourceManager& resources,
    const std::filesystem::path& ttf_path,
    float pixel_height,
    std::span<const uint32_t> extra_codepoints = {},
    float logical_scale = 1.f
  );
  static hierro::StatusOr<FontAtlas> load_from_memory(
    ResourceManager& resources,
    std::span<const uint8_t> ttf_bytes,
    float pixel_height,
    std::span<const uint32_t> extra_codepoints = {},
    float logical_scale = 1.f
  );
  static hierro::StatusOr<FontAtlas> load_ttf(
    ResourceManager& resources,
    const std::filesystem::path& ttf_path,
    float pixel_height,
    std::span<const uint32_t> extra_codepoints = {},
    float logical_scale = 1.f
  );
  static hierro::StatusOr<FontAtlas> load_ttf_memory(
    ResourceManager& resources,
    std::span<const uint8_t> ttf_bytes,
    float pixel_height,
    std::span<const uint32_t> extra_codepoints = {},
    float logical_scale = 1.f
  );
  // Self-contained 5x7 bitmap font, scaled by `scale`; no external file needed.
  static hierro::StatusOr<FontAtlas>
  create_builtin_bitmap(ResourceManager& resources, uint32_t scale = 1);

  bool valid() const;
  SampledImage texture() const;
  Extent2D atlas_extent() const;
  const FontGlyph* glyph(uint32_t codepoint) const;
  const FontGlyph* fallback_glyph() const;
  float ascent() const;
  float descent() const;
  float line_height() const;
  glm::vec2 measure_text(std::string_view utf8, float max_width = 0.f) const;
  TextLayout layout_text(std::string_view utf8, float max_width = 0.f) const;

  struct Impl;

private:
  explicit FontAtlas(std::shared_ptr<Impl> impl);
  std::shared_ptr<Impl> impl_;
};

} // namespace hierro
