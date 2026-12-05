#include "hierro/ui/font.hpp"
#include "hierro/core/fs.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/texture.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <utility>

namespace hierro {
namespace {
  constexpr uint32_t kReplacementCodepoint = 0xFFFDu;
  constexpr uint32_t kBuiltinCell = 8;

  struct RasterGlyph {
    uint32_t codepoint = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    float bearing_x = 0.f;
    float bearing_y = 0.f;
    float advance = 0.f;
    std::vector<uint8_t> bitmap;
  };

  constexpr std::array<std::array<uint8_t, 7>, 36> kBuiltinPatterns { {
    { 0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110 },
    { 0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110 },
    { 0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111 },
    { 0b11111, 0b00010, 0b00100, 0b00010, 0b00001, 0b10001, 0b01110 },
    { 0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010 },
    { 0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110 },
    { 0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110 },
    { 0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000 },
    { 0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110 },
    { 0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100 },
    { 0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001 },
    { 0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110 },
    { 0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110 },
    { 0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110 },
    { 0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111 },
    { 0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000 },
    { 0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111 },
    { 0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001 },
    { 0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110 },
    { 0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100 },
    { 0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001 },
    { 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111 },
    { 0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001 },
    { 0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001, 0b10001 },
    { 0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110 },
    { 0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000 },
    { 0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101 },
    { 0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001 },
    { 0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110 },
    { 0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100 },
    { 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110 },
    { 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100 },
    { 0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b11011, 0b10001 },
    { 0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001 },
    { 0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100 },
    { 0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111 },
  } };

  std::array<uint8_t, 7> builtin_pattern(uint32_t codepoint) {
    if (codepoint >= '0' && codepoint <= '9') {
      return kBuiltinPatterns[codepoint - '0'];
    }
    if (codepoint >= 'A' && codepoint <= 'Z') {
      return kBuiltinPatterns[10 + codepoint - 'A'];
    }
    if (codepoint >= 'a' && codepoint <= 'z') {
      return kBuiltinPatterns[10 + codepoint - 'a'];
    }
    // Question-mark fallback for punctuation and unknown glyphs.
    return { 0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b00000, 0b00100 };
  }

  uint32_t next_atlas_id() {
    static std::atomic<uint32_t> next { 0 };
    return next.fetch_add(1, std::memory_order_relaxed);
  }

  hierro::StatusOr<SampledImage> upload_atlas(
    ResourceManager& resources,
    std::vector<uint8_t> pixels,
    uint32_t width,
    uint32_t height
  ) {
    if (width == 0 || height == 0 || pixels.size() != size_t(width) * height * 4) {
      return hierro::InvalidArgument("font atlas has invalid dimensions");
    }
    const TextureDesc desc {
      width,
      height,
      Format::eR8G8B8A8Unorm,
      pixels.data(),
    };
    const auto name = "ui_font_atlas_" + std::to_string(next_atlas_id());
    ASSIGN_OR_RETURN(auto handle, resources.create_texture(name, desc, false));
    auto* texture = resources.get(handle);
    if (!texture) {
      return hierro::Internal("font atlas texture was not registered");
    }
    ASSIGN_OR_RETURN(auto handles, texture->handles());
    return SampledImage { handles.texture, handles.sampler };
  }

} // namespace

struct FontAtlas::Impl {
  SampledImage sampled {};
  std::unordered_map<uint32_t, FontGlyph> glyphs;
  FontGlyph fallback;
  float ascent = 0.f;
  float descent = 0.f;
  float line_height = 0.f;
  bool valid = false;
};

FontAtlas::FontAtlas() = default;

FontAtlas::FontAtlas(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}

FontAtlas::~FontAtlas() = default;

std::vector<uint32_t> decode_utf8(std::string_view utf8) {
  std::vector<uint32_t> result;
  result.reserve(utf8.size());
  size_t index = 0;
  while (index < utf8.size()) {
    const auto byte = static_cast<uint8_t>(utf8[index]);
    if (byte < 0x80u) {
      result.push_back(byte);
      ++index;
      continue;
    }
    uint32_t codepoint = 0;
    size_t length = 0;
    if (byte >= 0xC2u && byte <= 0xDFu) {
      codepoint = byte & 0x1Fu;
      length = 2;
    } else if (byte >= 0xE0u && byte <= 0xEFu) {
      codepoint = byte & 0x0Fu;
      length = 3;
    } else if (byte >= 0xF0u && byte <= 0xF4u) {
      codepoint = byte & 0x07u;
      length = 4;
    } else {
      result.push_back(kReplacementCodepoint);
      ++index;
      continue;
    }
    if (index + length > utf8.size()) {
      result.push_back(kReplacementCodepoint);
      ++index;
      continue;
    }
    bool valid = true;
    for (size_t i = 1; i < length; ++i) {
      const auto continuation = static_cast<uint8_t>(utf8[index + i]);
      if ((continuation & 0xC0u) != 0x80u) {
        valid = false;
        break;
      }
      codepoint = (codepoint << 6) | (continuation & 0x3Fu);
    }
    if (
      !valid || (length == 2 && codepoint < 0x80u) || (length == 3 && codepoint < 0x800u)
      || (length == 4 && codepoint < 0x10000u) || codepoint > 0x10FFFFu
      || (codepoint >= 0xD800u && codepoint <= 0xDFFFu)
    ) {
      result.push_back(kReplacementCodepoint);
      ++index;
      continue;
    }
    result.push_back(codepoint);
    index += length;
  }
  return result;
}

bool FontAtlas::valid() const {
  return this->impl_ && this->impl_->valid;
}

SampledImage FontAtlas::texture() const {
  return this->impl_ ? this->impl_->sampled : SampledImage {};
}

const FontGlyph* FontAtlas::glyph(uint32_t codepoint) const {
  if (!this->impl_) {
    return nullptr;
  }
  const auto found = this->impl_->glyphs.find(codepoint);
  return found == this->impl_->glyphs.end() ? nullptr : &found->second;
}

const FontGlyph* FontAtlas::fallback_glyph() const {
  return this->glyph('?');
}

float FontAtlas::ascent() const {
  return this->impl_ ? this->impl_->ascent : 0.f;
}

float FontAtlas::descent() const {
  return this->impl_ ? this->impl_->descent : 0.f;
}

float FontAtlas::line_height() const {
  return this->impl_ ? this->impl_->line_height : 0.f;
}

TextLayout FontAtlas::layout_text(std::string_view utf8, float max_width) const {
  TextLayout layout;
  if (!this->valid()) {
    return layout;
  }
  const auto codepoints = decode_utf8(utf8);
  const float line_height = std::max(this->line_height(), 1.f);
  float pen_x = 0.f;
  float baseline = this->ascent();
  float widest = 0.f;
  uint32_t line_count = 1;
  for (const uint32_t codepoint : codepoints) {
    if (codepoint == '\n') {
      widest = std::max(widest, pen_x);
      pen_x = 0.f;
      baseline += line_height;
      ++line_count;
      continue;
    }
    const FontGlyph* glyph = this->glyph(codepoint);
    if (!glyph) {
      glyph = this->fallback_glyph();
    }
    if (!glyph) {
      continue;
    }
    if (max_width > 0.f && pen_x > 0.f && pen_x + glyph->advance > max_width) {
      widest = std::max(widest, pen_x);
      pen_x = 0.f;
      baseline += line_height;
      ++line_count;
    }
    if (glyph->size.x > 0.f && glyph->size.y > 0.f) {
      layout.glyphs.push_back(
        TextGlyph {
          *glyph,
          glm::vec2(pen_x + glyph->bearing.x, baseline + glyph->bearing.y),
        }
      );
    }
    pen_x += glyph->advance;
    widest = std::max(widest, pen_x);
  }
  layout.size = glm::vec2(widest, line_height * float(line_count));
  return layout;
}

glm::vec2 FontAtlas::measure_text(std::string_view utf8, float max_width) const {
  return this->layout_text(utf8, max_width).size;
}

hierro::StatusOr<FontAtlas> FontAtlas::load_from_file(
  ResourceManager& resources,
  const std::filesystem::path& ttf_path,
  float pixel_height,
  std::span<const uint32_t> extra_codepoints
) {
  ASSIGN_OR_RETURN(auto bytes, hierro::read_to_bytes(ttf_path));
  return load_from_memory(
    resources,
    std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()),
    pixel_height,
    extra_codepoints
  );
}

hierro::StatusOr<FontAtlas> FontAtlas::load_from_memory(
  ResourceManager& resources,
  std::span<const uint8_t> ttf_bytes,
  float pixel_height,
  std::span<const uint32_t> extra_codepoints
) {
  if (ttf_bytes.empty() || pixel_height < 1.f) {
    return hierro::InvalidArgument("font atlas requires non-empty bytes and positive pixel height");
  }
  std::vector<uint8_t> bytes(ttf_bytes.begin(), ttf_bytes.end());
  stbtt_fontinfo info {};
  const int offset = stbtt_GetFontOffsetForIndex(bytes.data(), 0);
  if (offset < 0 || !stbtt_InitFont(&info, bytes.data(), offset)) {
    return hierro::InvalidArgument("failed to parse TrueType font");
  }
  const float scale = stbtt_ScaleForPixelHeight(&info, pixel_height);
  int ascent_raw = 0;
  int descent_raw = 0;
  int line_gap_raw = 0;
  stbtt_GetFontVMetrics(&info, &ascent_raw, &descent_raw, &line_gap_raw);

  std::vector<uint32_t> codepoints;
  codepoints.reserve(128 + extra_codepoints.size());
  for (uint32_t codepoint = 32; codepoint <= 126; ++codepoint) {
    codepoints.push_back(codepoint);
  }
  for (const uint32_t codepoint : extra_codepoints) {
    if (std::find(codepoints.begin(), codepoints.end(), codepoint) == codepoints.end()) {
      codepoints.push_back(codepoint);
    }
  }

  std::vector<RasterGlyph> raster;
  raster.reserve(codepoints.size());
  for (const uint32_t codepoint : codepoints) {
    int advance_raw = 0;
    int bearing_raw = 0;
    stbtt_GetCodepointHMetrics(&info, codepoint, &advance_raw, &bearing_raw);
    RasterGlyph glyph;
    glyph.codepoint = codepoint;
    glyph.advance = float(advance_raw) * scale;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetCodepointBitmapBox(&info, codepoint, scale, scale, &x0, &y0, &x1, &y1);
    glyph.width = static_cast<uint32_t>(std::max(x1 - x0, 0));
    glyph.height = static_cast<uint32_t>(std::max(y1 - y0, 0));
    glyph.bearing_x = float(x0);
    glyph.bearing_y = float(y0);
    if (glyph.width > 0 && glyph.height > 0) {
      glyph.bitmap.resize(size_t(glyph.width) * glyph.height);
      stbtt_MakeCodepointBitmap(
        &info,
        glyph.bitmap.data(),
        static_cast<int>(glyph.width),
        static_cast<int>(glyph.height),
        static_cast<int>(glyph.width),
        scale,
        scale,
        codepoint
      );
    }
    raster.push_back(std::move(glyph));
  }

  uint32_t atlas_width = 512;
  for (const auto& glyph : raster) {
    if (glyph.width + 2 > atlas_width) {
      atlas_width = 1024;
      break;
    }
  }
  uint32_t x = 0;
  uint32_t y = 0;
  uint32_t row_height = 0;
  for (auto& glyph : raster) {
    if (glyph.width == 0 || glyph.height == 0) {
      continue;
    }
    if (glyph.width + 2 > atlas_width) {
      return hierro::Unsupported("font glyph is wider than the font atlas");
    }
    if (x + glyph.width + 2 > atlas_width) {
      x = 0;
      y += row_height + 1;
      row_height = 0;
    }
    glyph.bitmap.shrink_to_fit();
    x += glyph.width + 2;
    row_height = std::max(row_height, glyph.height);
  }
  const uint32_t atlas_height = y + row_height + 1;
  if (atlas_height == 0) {
    return hierro::InvalidArgument("font atlas contains no rasterizable glyphs");
  }

  std::vector<uint8_t> pixels(size_t(atlas_width) * atlas_height * 4, 0);
  std::unordered_map<uint32_t, FontGlyph> glyphs;
  x = 0;
  y = 0;
  row_height = 0;
  for (auto& raster_glyph : raster) {
    if (raster_glyph.width > 0 && raster_glyph.height > 0) {
      if (x + raster_glyph.width + 2 > atlas_width) {
        x = 0;
        y += row_height + 1;
        row_height = 0;
      }
      for (uint32_t row = 0; row < raster_glyph.height; ++row) {
        for (uint32_t column = 0; column < raster_glyph.width; ++column) {
          const uint8_t coverage = raster_glyph.bitmap[size_t(row) * raster_glyph.width + column];
          const size_t pixel = (size_t(y + row) * atlas_width + x + column) * 4;
          pixels[pixel + 0] = 255;
          pixels[pixel + 1] = 255;
          pixels[pixel + 2] = 255;
          pixels[pixel + 3] = coverage;
        }
      }
      FontGlyph glyph;
      glyph.uv_min = glm::vec2(float(x) / float(atlas_width), float(y) / float(atlas_height));
      glyph.uv_max = glm::vec2(
        float(x + raster_glyph.width) / float(atlas_width),
        float(y + raster_glyph.height) / float(atlas_height)
      );
      glyph.size = glm::vec2(float(raster_glyph.width), float(raster_glyph.height));
      glyph.bearing = glm::vec2(raster_glyph.bearing_x, raster_glyph.bearing_y);
      glyph.advance = raster_glyph.advance;
      glyphs.emplace(raster_glyph.codepoint, glyph);
      x += raster_glyph.width + 2;
      row_height = std::max(row_height, raster_glyph.height);
    } else if (raster_glyph.codepoint == ' ' || raster_glyph.codepoint == '\t') {
      FontGlyph glyph;
      glyph.advance = raster_glyph.advance;
      glyphs.emplace(raster_glyph.codepoint, glyph);
    }
  }

  ASSIGN_OR_RETURN(
    auto sampled,
    upload_atlas(resources, std::move(pixels), atlas_width, atlas_height)
  );
  auto impl = std::make_shared<Impl>();
  impl->sampled = sampled;
  impl->glyphs = std::move(glyphs);
  impl->ascent = float(ascent_raw) * scale;
  impl->descent = float(descent_raw) * scale;
  impl->line_height = float(ascent_raw - descent_raw + line_gap_raw) * scale;
  impl->valid = true;
  const auto fallback = impl->glyphs.find('?');
  if (fallback != impl->glyphs.end()) {
    impl->fallback = fallback->second;
  }
  return FontAtlas(std::move(impl));
}

hierro::StatusOr<FontAtlas>
FontAtlas::create_builtin_bitmap(ResourceManager& resources, uint32_t scale) {
  scale = std::max(scale, 1u);
  const uint32_t cell = kBuiltinCell * scale;
  constexpr uint32_t columns = 16;
  constexpr uint32_t rows = 6;
  const uint32_t atlas_width = columns * cell;
  const uint32_t atlas_height = rows * cell;
  std::vector<uint8_t> pixels(size_t(atlas_width) * atlas_height * 4, 0);
  std::unordered_map<uint32_t, FontGlyph> glyphs;
  for (uint32_t codepoint = 32; codepoint <= 126; ++codepoint) {
    const uint32_t index = codepoint - 32;
    const uint32_t cell_x = (index % columns) * cell;
    const uint32_t cell_y = (index / columns) * cell;
    const auto pattern = codepoint == ' ' ? std::array<uint8_t, 7> {} : builtin_pattern(codepoint);
    for (uint32_t py = 0; py < 7; ++py) {
      for (uint32_t px = 0; px < 5; ++px) {
        if ((pattern[py] & (1u << (4u - px))) == 0u) {
          continue;
        }
        for (uint32_t sy = 0; sy < scale; ++sy) {
          for (uint32_t sx = 0; sx < scale; ++sx) {
            const size_t pixel =
              (size_t(cell_y + py * scale + sy) * atlas_width + cell_x + px * scale + sx) * 4;
            pixels[pixel + 0] = 255;
            pixels[pixel + 1] = 255;
            pixels[pixel + 2] = 255;
            pixels[pixel + 3] = 255;
          }
        }
      }
    }
    FontGlyph glyph;
    glyph.uv_min =
      glm::vec2(float(cell_x) / float(atlas_width), float(cell_y) / float(atlas_height));
    glyph.uv_max = glm::vec2(
      float(cell_x + cell) / float(atlas_width),
      float(cell_y + cell) / float(atlas_height)
    );
    glyph.size = glm::vec2(float(cell), float(cell));
    glyph.bearing = glm::vec2(0.f, -float(7 * scale));
    glyph.advance = float(cell);
    glyphs.emplace(codepoint, glyph);
  }
  ASSIGN_OR_RETURN(
    auto sampled,
    upload_atlas(resources, std::move(pixels), atlas_width, atlas_height)
  );
  auto impl = std::make_shared<Impl>();
  impl->sampled = sampled;
  impl->glyphs = std::move(glyphs);
  impl->ascent = float(7 * scale);
  impl->descent = float(scale);
  impl->line_height = float(9 * scale);
  impl->valid = true;
  const auto fallback = impl->glyphs.find('?');
  if (fallback != impl->glyphs.end()) {
    impl->fallback = fallback->second;
  }
  return FontAtlas(std::move(impl));
}

} // namespace hierro
