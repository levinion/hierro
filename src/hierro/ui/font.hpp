#pragma once

#include "hierro/core/asset/handle.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/rhi/texture.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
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
  SampledImage texture {};
};

struct TextLayout {
  std::vector<TextGlyph> glyphs;
  glm::vec2 size { 0.f };
};

// Decodes UTF-8 into Unicode scalar values. Invalid sequences are replaced by
// U+FFFD and consume one byte, so malformed input never stalls or throws.
std::vector<uint32_t> decode_utf8(std::string_view utf8);
// UTF-8 byte-boundary navigation used by text editing widgets.
size_t utf8_prev_boundary(std::string_view utf8, size_t offset);
size_t utf8_next_boundary(std::string_view utf8, size_t offset);

class FontAtlas {
public:
  FontAtlas();
  FontAtlas(const FontAtlas&) = default;
  FontAtlas(FontAtlas&&) noexcept = default;
  FontAtlas& operator=(const FontAtlas&) = default;
  FontAtlas& operator=(FontAtlas&&) noexcept = default;
  ~FontAtlas();

  // Pure CPU decoding. No GPU or Vulkan calls are made; call upload() on the
  // main thread before using the atlas for rendering.
  static hierro::StatusOr<FontAtlas> parse_file(
    const std::filesystem::path& ttf_path,
    float pixel_height,
    std::span<const uint32_t> extra_codepoints = {},
    float logical_scale = 1.f
  );
  static hierro::StatusOr<FontAtlas> parse_memory(
    std::span<const uint8_t> ttf_bytes,
    float pixel_height,
    std::span<const uint32_t> extra_codepoints = {},
    float logical_scale = 1.f
  );
  // Uploads the parsed CPU atlas to GPU resources. Idempotent.
  hierro::Status upload(ResourceManager& resources);
  // Releases all atlas texture pages owned by this atlas.
  void release_textures(ResourceManager& resources);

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

  struct ResolvedGlyph {
    FontGlyph glyph;
    SampledImage texture {};
  };

  bool valid() const;
  SampledImage texture() const;
  Extent2D atlas_extent() const;
  // Appends a fallback font. Fallbacks are searched in append order after the
  // primary atlas. Each fallback may own its own texture pages.
  void add_fallback(FontAtlas fallback);
  const FontGlyph* glyph(uint32_t codepoint) const;
  const FontGlyph* fallback_glyph() const;
  std::optional<ResolvedGlyph> resolve_glyph(uint32_t codepoint) const;
  // Rasterizes additional codepoints on demand into a new atlas page. This is
  // intended for large scripts such as CJK so startup only packs ASCII.
  hierro::Status
  ensure_codepoints(ResourceManager& resources, std::span<const uint32_t> codepoints);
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
