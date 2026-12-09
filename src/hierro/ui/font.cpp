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

  constexpr std::array<std::array<uint8_t, 7>, 36> kBuiltinAlphanumeric { {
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

  // Printable ASCII 0x20..0x40: space, punctuation, digits and '@'.
  constexpr std::array<std::array<uint8_t, 7>, 33> kBuiltinPunctuation { {
    { 0, 0, 0, 0, 0, 0, 0 },
    { 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00000, 0b00100 },
    { 0b01010, 0b01010, 0b01010, 0, 0, 0, 0 },
    { 0b01010, 0b11111, 0b01010, 0b01010, 0b11111, 0b01010, 0 },
    { 0b00100, 0b01111, 0b10100, 0b01110, 0b00101, 0b11110, 0b00100 },
    { 0b11001, 0b11010, 0b00100, 0b01000, 0b10110, 0b00110, 0 },
    { 0b01100, 0b10010, 0b10100, 0b01000, 0b10101, 0b10010, 0b01101 },
    { 0b00100, 0b00100, 0, 0, 0, 0, 0 },
    { 0b00010, 0b00100, 0b01000, 0b01000, 0b01000, 0b00100, 0b00010 },
    { 0b01000, 0b00100, 0b00010, 0b00010, 0b00010, 0b00100, 0b01000 },
    { 0b00000, 0b10101, 0b01110, 0b11111, 0b01110, 0b10101, 0 },
    { 0, 0b00100, 0b00100, 0b11111, 0b00100, 0b00100, 0 },
    { 0, 0, 0, 0, 0b00100, 0b00100, 0b01000 },
    { 0, 0, 0, 0b11111, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0b00100, 0b00100 },
    { 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0, 0 },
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
    { 0, 0b00100, 0, 0, 0b00100, 0, 0 },
    { 0, 0b00100, 0, 0, 0b00100, 0b00100, 0b01000 },
    { 0b00010, 0b00100, 0b01000, 0b10000, 0b01000, 0b00100, 0b00010 },
    { 0, 0, 0b11111, 0, 0b11111, 0, 0 },
    { 0b01000, 0b00100, 0b00010, 0b00001, 0b00010, 0b00100, 0b01000 },
    { 0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b00000, 0b00100 },
    { 0b01110, 0b10001, 0b10111, 0b10101, 0b10111, 0b10000, 0b01110 },
  } };

  constexpr std::array<std::array<uint8_t, 7>, 26> kBuiltinLowercase { {
    { 0, 0, 0b01110, 0b00001, 0b01111, 0b10001, 0b01111 },
    { 0b10000, 0b10000, 0b11110, 0b10001, 0b10001, 0b10001, 0b11110 },
    { 0, 0, 0b01110, 0b10001, 0b10000, 0b10001, 0b01110 },
    { 0b00001, 0b00001, 0b01111, 0b10001, 0b10001, 0b10001, 0b01111 },
    { 0, 0, 0b01110, 0b10001, 0b11111, 0b10000, 0b01111 },
    { 0b00110, 0b01001, 0b01000, 0b11110, 0b01000, 0b01000, 0b01000 },
    { 0, 0b01111, 0b10001, 0b10001, 0b01111, 0b00001, 0b01110 },
    { 0b10000, 0b10000, 0b11110, 0b10001, 0b10001, 0b10001, 0b10001 },
    { 0b00100, 0, 0b01100, 0b00100, 0b00100, 0b00100, 0b01110 },
    { 0b00010, 0, 0b00110, 0b00010, 0b00010, 0b10010, 0b01100 },
    { 0b10000, 0b10000, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010 },
    { 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110 },
    { 0, 0, 0b11010, 0b10101, 0b10101, 0b10001, 0b10001 },
    { 0, 0, 0b11110, 0b10001, 0b10001, 0b10001, 0b10001 },
    { 0, 0, 0b01110, 0b10001, 0b10001, 0b10001, 0b01110 },
    { 0, 0, 0b11110, 0b10001, 0b11110, 0b10000, 0b10000 },
    { 0, 0, 0b01111, 0b10001, 0b01111, 0b00001, 0b00001 },
    { 0, 0, 0b10110, 0b11001, 0b10000, 0b10000, 0b10000 },
    { 0, 0, 0b01111, 0b10000, 0b01110, 0b00001, 0b11110 },
    { 0b01000, 0b01000, 0b11100, 0b01000, 0b01000, 0b01001, 0b00110 },
    { 0, 0, 0b10001, 0b10001, 0b10001, 0b10011, 0b01101 },
    { 0, 0, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100 },
    { 0, 0, 0b10001, 0b10001, 0b10101, 0b10101, 0b01010 },
    { 0, 0, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001 },
    { 0, 0, 0b10001, 0b10001, 0b01111, 0b00001, 0b01110 },
    { 0, 0, 0b11111, 0b00010, 0b00100, 0b01000, 0b11111 },
  } };

  // 0x5B..0x60 and 0x7B..0x7E.
  constexpr std::array<std::array<uint8_t, 7>, 10> kBuiltinSymbols { {
    { 0b01110, 0b01000, 0b01000, 0b01000, 0b01000, 0b01000, 0b01110 },
    { 0b10000, 0b01000, 0b00100, 0b00010, 0b00001, 0, 0 },
    { 0b01110, 0b00010, 0b00010, 0b00010, 0b00010, 0b00010, 0b01110 },
    { 0b00100, 0b01010, 0b10001, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0b11111 },
    { 0b01000, 0b00100, 0, 0, 0, 0, 0 },
    { 0b00010, 0b00100, 0b00100, 0b01000, 0b00100, 0b00100, 0b00010 },
    { 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100 },
    { 0b01000, 0b00100, 0b00100, 0b00010, 0b00100, 0b00100, 0b01000 },
    { 0b00000, 0b01000, 0b10101, 0b00010, 0, 0, 0 },
  } };

  constexpr std::array<uint8_t, 7> kBuiltinFallback {
    0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b00000, 0b00100,
  };

  std::array<uint8_t, 7> builtin_pattern(uint32_t codepoint) {
    if (codepoint >= '0' && codepoint <= '9') {
      return kBuiltinAlphanumeric[codepoint - '0'];
    }
    if (codepoint >= 'A' && codepoint <= 'Z') {
      return kBuiltinAlphanumeric[10 + codepoint - 'A'];
    }
    if (codepoint >= 'a' && codepoint <= 'z') {
      return kBuiltinLowercase[codepoint - 'a'];
    }
    if (codepoint >= 0x20u && codepoint <= 0x40u) {
      return kBuiltinPunctuation[codepoint - 0x20u];
    }
    if (codepoint >= 0x5Bu && codepoint <= 0x60u) {
      return kBuiltinSymbols[codepoint - 0x5Bu];
    }
    if (codepoint >= 0x7Bu && codepoint <= 0x7Eu) {
      return kBuiltinSymbols[6u + codepoint - 0x7Bu];
    }
    return kBuiltinFallback;
  }

  uint32_t next_atlas_id() {
    static std::atomic<uint32_t> next { 0 };
    return next.fetch_add(1, std::memory_order_relaxed);
  }

  struct UploadedAtlas {
    TextureHandle handle {};
    SampledImage sampled {};
  };

  hierro::StatusOr<UploadedAtlas> upload_atlas(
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
    HIERRO_ASSIGN_OR_RETURN(auto handle, resources.create_texture(name, desc, false));
    auto* texture = resources.get(handle);
    if (!texture) {
      return hierro::Internal("font atlas texture was not registered");
    }
    HIERRO_ASSIGN_OR_RETURN(auto handles, texture->handles());
    return UploadedAtlas { handle, SampledImage { handles.texture, handles.sampler } };
  }

  FontGlyph make_packed_glyph(
    const stbtt_packedchar& packed_glyph,
    uint32_t atlas_width,
    uint32_t atlas_height,
    float logical_scale
  ) {
    FontGlyph glyph;
    if (packed_glyph.x1 > packed_glyph.x0 && packed_glyph.y1 > packed_glyph.y0) {
      glyph.uv_min = glm::vec2(
        float(packed_glyph.x0) / float(atlas_width),
        float(packed_glyph.y0) / float(atlas_height)
      );
      glyph.uv_max = glm::vec2(
        float(packed_glyph.x1) / float(atlas_width),
        float(packed_glyph.y1) / float(atlas_height)
      );
      glyph.size =
        glm::vec2(packed_glyph.xoff2 - packed_glyph.xoff, packed_glyph.yoff2 - packed_glyph.yoff);
      glyph.bearing = glm::vec2(packed_glyph.xoff, packed_glyph.yoff);
    }
    glyph.advance = packed_glyph.xadvance;
    if (logical_scale != 1.f && logical_scale > 0.f) {
      glyph.size *= logical_scale;
      glyph.bearing *= logical_scale;
      glyph.advance *= logical_scale;
    }
    return glyph;
  }

  std::vector<uint8_t>
  make_alpha_rgba(const std::vector<uint8_t>& alpha_bitmap, uint32_t width, uint32_t height) {
    std::vector<uint8_t> pixels(size_t(width) * height * 4, 0);
    for (size_t i = 0; i < alpha_bitmap.size(); ++i) {
      pixels[i * 4 + 0] = 255;
      pixels[i * 4 + 1] = 255;
      pixels[i * 4 + 2] = 255;
      pixels[i * 4 + 3] = alpha_bitmap[i];
    }
    return pixels;
  }

} // namespace

struct FontAtlas::Impl {
  SampledImage sampled {};
  std::unordered_map<uint32_t, FontGlyph> glyphs;
  FontGlyph fallback;
  float ascent = 0.f;
  float descent = 0.f;
  float line_height = 0.f;
  Extent2D atlas_extent {};
  std::unordered_map<uint32_t, SampledImage> glyph_textures;
  std::vector<TextureHandle> texture_handles;
  std::vector<FontAtlas> fallbacks;
  std::vector<uint8_t> ttf_bytes;
  std::vector<uint8_t> atlas_pixels;
  float pixel_height = 0.f;
  float logical_scale = 1.f;
  bool parsed = false;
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

size_t utf8_prev_boundary(std::string_view utf8, size_t offset) {
  if (offset == 0 || utf8.empty()) {
    return 0;
  }
  offset = std::min(offset, utf8.size());
  --offset;
  while (offset > 0 && (static_cast<uint8_t>(utf8[offset]) & 0xC0u) == 0x80u) {
    --offset;
  }
  return offset;
}

size_t utf8_next_boundary(std::string_view utf8, size_t offset) {
  if (offset >= utf8.size()) {
    return utf8.size();
  }
  ++offset;
  while (offset < utf8.size() && (static_cast<uint8_t>(utf8[offset]) & 0xC0u) == 0x80u) {
    ++offset;
  }
  return offset;
}

bool FontAtlas::valid() const {
  return this->impl_ && this->impl_->valid;
}

SampledImage FontAtlas::texture() const {
  return this->impl_ ? this->impl_->sampled : SampledImage {};
}

Extent2D FontAtlas::atlas_extent() const {
  return this->impl_ ? this->impl_->atlas_extent : Extent2D {};
}

void FontAtlas::add_fallback(FontAtlas fallback) {
  if (!this->impl_ || !fallback.impl_ || !fallback.impl_->valid) {
    return;
  }
  this->impl_->fallbacks.push_back(std::move(fallback));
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

std::optional<FontAtlas::ResolvedGlyph> FontAtlas::resolve_glyph(uint32_t codepoint) const {
  if (!this->impl_ || !this->impl_->valid) {
    return std::nullopt;
  }
  if (const auto found = this->impl_->glyphs.find(codepoint); found != this->impl_->glyphs.end()) {
    SampledImage texture = this->impl_->sampled;
    if (
      const auto page = this->impl_->glyph_textures.find(codepoint);
      page != this->impl_->glyph_textures.end()
    ) {
      texture = page->second;
    }
    return ResolvedGlyph { found->second, texture };
  }
  for (const auto& fallback : this->impl_->fallbacks) {
    if (auto resolved = fallback.resolve_glyph(codepoint); resolved) {
      return resolved;
    }
  }
  return std::nullopt;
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
    auto resolved = this->resolve_glyph(codepoint);
    if (!resolved) {
      resolved = this->resolve_glyph('?');
    }
    if (!resolved) {
      continue;
    }
    const auto& glyph = resolved->glyph;
    if (max_width > 0.f && pen_x > 0.f && pen_x + glyph.advance > max_width) {
      widest = std::max(widest, pen_x);
      pen_x = 0.f;
      baseline += line_height;
      ++line_count;
    }
    if (glyph.size.x > 0.f && glyph.size.y > 0.f) {
      layout.glyphs.push_back(
        TextGlyph {
          glyph,
          glm::vec2(pen_x + glyph.bearing.x, baseline + glyph.bearing.y),
          resolved->texture,
        }
      );
    }
    pen_x += glyph.advance;
    widest = std::max(widest, pen_x);
  }
  layout.size = glm::vec2(widest, line_height * float(line_count));
  return layout;
}

glm::vec2 FontAtlas::measure_text(std::string_view utf8, float max_width) const {
  return this->layout_text(utf8, max_width).size;
}

hierro::Status
FontAtlas::ensure_codepoints(ResourceManager& resources, std::span<const uint32_t> codepoints) {
  if (!this->impl_ || !this->impl_->valid) {
    return hierro::Unsupported("font atlas is not initialized");
  }

  std::vector<uint32_t> missing;
  missing.reserve(codepoints.size());
  for (const uint32_t codepoint : codepoints) {
    if (
      codepoint > 0x10FFFFu || (codepoint >= 0xD800u && codepoint <= 0xDFFFu) || codepoint < 0x20u
    ) {
      continue;
    }
    if (!this->resolve_glyph(codepoint)) {
      missing.push_back(codepoint);
    }
  }
  if (missing.empty()) {
    return hierro::Ok();
  }

  if (!this->impl_->ttf_bytes.empty() && this->impl_->pixel_height >= 1.f) {
    stbtt_fontinfo info {};
    const int offset = stbtt_GetFontOffsetForIndex(this->impl_->ttf_bytes.data(), 0);
    if (offset >= 0 && stbtt_InitFont(&info, this->impl_->ttf_bytes.data(), offset)) {
      std::vector<uint32_t> packable;
      packable.reserve(missing.size());
      for (const uint32_t codepoint : missing) {
        if (stbtt_FindGlyphIndex(&info, int(codepoint)) != 0) {
          packable.push_back(codepoint);
        }
      }
      if (!packable.empty()) {
        constexpr uint32_t page_width = 1024;
        constexpr uint32_t page_height = 1024;
        std::vector<uint8_t> alpha_bitmap(size_t(page_width) * page_height, 0);
        stbtt_pack_context pack {};
        if (!stbtt_PackBegin(
              &pack,
              alpha_bitmap.data(),
              int(page_width),
              int(page_height),
              0,
              3,
              nullptr
            )) {
          return hierro::Unsupported("font atlas page could not be initialized");
        }
        stbtt_PackSetOversampling(&pack, 2, 2);
        std::vector<std::pair<uint32_t, stbtt_packedchar>> packed_glyphs;
        packed_glyphs.reserve(packable.size());
        for (const uint32_t codepoint : packable) {
          int value = int(codepoint);
          stbtt_packedchar packed {};
          stbtt_pack_range range {};
          range.font_size = this->impl_->pixel_height;
          range.array_of_unicode_codepoints = &value;
          range.num_chars = 1;
          range.chardata_for_range = &packed;
          if (stbtt_PackFontRanges(&pack, this->impl_->ttf_bytes.data(), 0, &range, 1) == 0) {
            stbtt_PackEnd(&pack);
            return hierro::ResourceExhausted("font atlas page is full");
          }
          packed_glyphs.emplace_back(codepoint, packed);
        }
        stbtt_PackEnd(&pack);
        if (!packed_glyphs.empty()) {
          HIERRO_ASSIGN_OR_RETURN(
            auto uploaded,
            upload_atlas(
              resources,
              make_alpha_rgba(alpha_bitmap, page_width, page_height),
              page_width,
              page_height
            )
          );
          this->impl_->texture_handles.push_back(uploaded.handle);
          for (const auto& [codepoint, packed] : packed_glyphs) {
            this->impl_->glyphs.insert_or_assign(
              codepoint,
              make_packed_glyph(packed, page_width, page_height, this->impl_->logical_scale)
            );
            this->impl_->glyph_textures.insert_or_assign(codepoint, uploaded.sampled);
          }
        }
      }
    }
  }

  std::vector<uint32_t> remaining;
  remaining.reserve(missing.size());
  for (const uint32_t codepoint : missing) {
    if (!this->resolve_glyph(codepoint)) {
      remaining.push_back(codepoint);
    }
  }
  for (auto& fallback : this->impl_->fallbacks) {
    HIERRO_RETURN_IF_ERROR(fallback.ensure_codepoints(resources, remaining));
  }
  return hierro::Ok();
}

hierro::StatusOr<FontAtlas> FontAtlas::load_from_file(
  ResourceManager& resources,
  const std::filesystem::path& ttf_path,
  float pixel_height,
  std::span<const uint32_t> extra_codepoints,
  float logical_scale
) {
  HIERRO_ASSIGN_OR_RETURN(auto bytes, hierro::read_to_bytes(ttf_path));
  return load_from_memory(
    resources,
    std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()),
    pixel_height,
    extra_codepoints,
    logical_scale
  );
}

hierro::StatusOr<FontAtlas> FontAtlas::load_ttf(
  ResourceManager& resources,
  const std::filesystem::path& ttf_path,
  float pixel_height,
  std::span<const uint32_t> extra_codepoints,
  float logical_scale
) {
  HIERRO_ASSIGN_OR_RETURN(auto bytes, hierro::read_to_bytes(ttf_path));
  return load_ttf_memory(
    resources,
    std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()),
    pixel_height,
    extra_codepoints,
    logical_scale
  );
}

hierro::StatusOr<FontAtlas> FontAtlas::load_ttf_memory(
  ResourceManager& resources,
  std::span<const uint8_t> ttf_bytes,
  float pixel_height,
  std::span<const uint32_t> extra_codepoints,
  float logical_scale
) {
  return load_from_memory(resources, ttf_bytes, pixel_height, extra_codepoints, logical_scale);
}

hierro::StatusOr<FontAtlas> FontAtlas::parse_file(
  const std::filesystem::path& ttf_path,
  float pixel_height,
  std::span<const uint32_t> extra_codepoints,
  float logical_scale
) {
  HIERRO_ASSIGN_OR_RETURN(auto bytes, hierro::read_to_bytes(ttf_path));
  return parse_memory(
    std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()),
    pixel_height,
    extra_codepoints,
    logical_scale
  );
}

hierro::StatusOr<FontAtlas> FontAtlas::parse_memory(
  std::span<const uint8_t> ttf_bytes,
  float pixel_height,
  std::span<const uint32_t> extra_codepoints,
  float logical_scale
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

  constexpr uint32_t atlas_width = 512;
  constexpr uint32_t atlas_height = 512;
  std::vector<uint8_t> alpha_bitmap(size_t(atlas_width) * atlas_height, 0);
  std::array<stbtt_packedchar, 95> packed {};
  stbtt_pack_context pack {};
  if (!stbtt_PackBegin(
        &pack,
        alpha_bitmap.data(),
        int(atlas_width),
        int(atlas_height),
        0,
        3,
        nullptr
      )) {
    return hierro::Unsupported("font atlas could not be initialized");
  }
  stbtt_PackSetOversampling(&pack, 2, 2);
  stbtt_pack_range ascii_range {};
  ascii_range.font_size = pixel_height;
  ascii_range.first_unicode_codepoint_in_range = 32;
  ascii_range.num_chars = 95;
  ascii_range.chardata_for_range = packed.data();
  const bool ascii_packed = stbtt_PackFontRanges(&pack, bytes.data(), 0, &ascii_range, 1) != 0;

  std::vector<std::pair<uint32_t, stbtt_packedchar>> extra_packed;
  extra_packed.reserve(extra_codepoints.size());
  for (const uint32_t codepoint : extra_codepoints) {
    if (codepoint < 32u || codepoint > 126u) {
      int value = int(codepoint);
      stbtt_packedchar glyph {};
      stbtt_pack_range range {};
      range.font_size = pixel_height;
      range.array_of_unicode_codepoints = &value;
      range.num_chars = 1;
      range.chardata_for_range = &glyph;
      if (stbtt_PackFontRanges(&pack, bytes.data(), 0, &range, 1) != 0) {
        extra_packed.emplace_back(codepoint, glyph);
      }
    }
  }
  stbtt_PackEnd(&pack);
  if (!ascii_packed) {
    return hierro::Unsupported("printable ASCII did not fit into the font atlas");
  }

  std::vector<uint8_t> pixels(size_t(atlas_width) * atlas_height * 4, 0);
  for (size_t i = 0; i < alpha_bitmap.size(); ++i) {
    pixels[i * 4 + 0] = 255;
    pixels[i * 4 + 1] = 255;
    pixels[i * 4 + 2] = 255;
    pixels[i * 4 + 3] = alpha_bitmap[i];
  }
  std::unordered_map<uint32_t, FontGlyph> glyphs;
  const auto add_glyph = [&](uint32_t codepoint, const stbtt_packedchar& packed_glyph) {
    FontGlyph glyph;
    if (packed_glyph.x1 > packed_glyph.x0 && packed_glyph.y1 > packed_glyph.y0) {
      glyph.uv_min = glm::vec2(
        float(packed_glyph.x0) / float(atlas_width),
        float(packed_glyph.y0) / float(atlas_height)
      );
      glyph.uv_max = glm::vec2(
        float(packed_glyph.x1) / float(atlas_width),
        float(packed_glyph.y1) / float(atlas_height)
      );
      glyph.size =
        glm::vec2(packed_glyph.xoff2 - packed_glyph.xoff, packed_glyph.yoff2 - packed_glyph.yoff);
      glyph.bearing = glm::vec2(packed_glyph.xoff, packed_glyph.yoff);
    }
    glyph.advance = packed_glyph.xadvance;
    glyphs.emplace(codepoint, glyph);
  };
  for (uint32_t i = 0; i < packed.size(); ++i) {
    add_glyph(32u + i, packed[i]);
  }
  for (const auto& [codepoint, packed_glyph] : extra_packed) {
    add_glyph(codepoint, packed_glyph);
  }

  auto impl = std::make_shared<Impl>();
  impl->glyphs = std::move(glyphs);
  impl->atlas_extent = { atlas_width, atlas_height };
  impl->ttf_bytes = std::move(bytes);
  impl->atlas_pixels = std::move(pixels);
  impl->pixel_height = pixel_height;
  impl->logical_scale = logical_scale;
  impl->ascent = float(ascent_raw) * scale;
  impl->descent = float(descent_raw) * scale;
  impl->line_height = float(ascent_raw - descent_raw + line_gap_raw) * scale;
  if (logical_scale != 1.f && logical_scale > 0.f) {
    for (auto& [codepoint, glyph] : impl->glyphs) {
      (void)codepoint;
      glyph.size *= logical_scale;
      glyph.bearing *= logical_scale;
      glyph.advance *= logical_scale;
    }
    impl->ascent *= logical_scale;
    impl->descent *= logical_scale;
    impl->line_height *= logical_scale;
  }
  impl->parsed = true;
  const auto fallback = impl->glyphs.find('?');
  if (fallback != impl->glyphs.end()) {
    impl->fallback = fallback->second;
  }
  return FontAtlas(std::move(impl));
}

hierro::Status FontAtlas::upload(ResourceManager& resources) {
  if (!this->impl_ || !this->impl_->parsed) {
    return hierro::FailedPrecondition("font atlas has not been parsed");
  }
  if (this->impl_->valid) {
    return hierro::Ok();
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto uploaded,
    upload_atlas(
      resources,
      std::move(this->impl_->atlas_pixels),
      this->impl_->atlas_extent.width,
      this->impl_->atlas_extent.height
    )
  );
  this->impl_->sampled = uploaded.sampled;
  this->impl_->texture_handles.push_back(uploaded.handle);
  this->impl_->valid = true;
  return hierro::Ok();
}

void FontAtlas::release_textures(ResourceManager& resources) {
  if (!this->impl_) {
    return;
  }
  for (const auto handle : this->impl_->texture_handles) {
    (void)resources.destroy(handle);
  }
  this->impl_->texture_handles.clear();
  this->impl_->sampled = {};
  this->impl_->glyph_textures.clear();
  this->impl_->valid = false;
}

hierro::StatusOr<FontAtlas> FontAtlas::load_from_memory(
  ResourceManager& resources,
  std::span<const uint8_t> ttf_bytes,
  float pixel_height,
  std::span<const uint32_t> extra_codepoints,
  float logical_scale
) {
  HIERRO_ASSIGN_OR_RETURN(
    auto atlas,
    parse_memory(ttf_bytes, pixel_height, extra_codepoints, logical_scale)
  );
  HIERRO_RETURN_IF_ERROR(atlas.upload(resources));
  return atlas;
}

hierro::StatusOr<FontAtlas>
FontAtlas::create_builtin_bitmap(ResourceManager& resources, uint32_t scale) {
  scale = std::max(scale, 1u);
  constexpr uint32_t padding = 2;
  const uint32_t glyph_width = 5 * scale;
  const uint32_t glyph_height = 7 * scale;
  const uint32_t cell_width = glyph_width + padding * 2 * scale;
  const uint32_t cell_height = glyph_height + padding * 2 * scale;
  constexpr uint32_t columns = 16;
  constexpr uint32_t rows = 6;
  const uint32_t atlas_width = columns * cell_width;
  const uint32_t atlas_height = rows * cell_height;
  std::vector<uint8_t> pixels(size_t(atlas_width) * atlas_height * 4, 0);
  std::unordered_map<uint32_t, FontGlyph> glyphs;
  for (uint32_t codepoint = 32; codepoint <= 126; ++codepoint) {
    const uint32_t index = codepoint - 32;
    const uint32_t cell_x = (index % columns) * cell_width;
    const uint32_t cell_y = (index / columns) * cell_height;
    const auto pattern = codepoint == ' ' ? std::array<uint8_t, 7> {} : builtin_pattern(codepoint);
    for (uint32_t py = 0; py < 7; ++py) {
      for (uint32_t px = 0; px < 5; ++px) {
        if ((pattern[py] & (1u << (4u - px))) == 0u) {
          continue;
        }
        for (uint32_t sy = 0; sy < scale; ++sy) {
          for (uint32_t sx = 0; sx < scale; ++sx) {
            const size_t pixel = (size_t(cell_y + (padding + py) * scale + sy) * atlas_width
                                  + cell_x + (padding + px) * scale + sx)
              * 4;
            pixels[pixel + 0] = 255;
            pixels[pixel + 1] = 255;
            pixels[pixel + 2] = 255;
            pixels[pixel + 3] = 255;
          }
        }
      }
    }
    FontGlyph glyph;
    glyph.uv_min = glm::vec2(
      float(cell_x + padding * scale) / float(atlas_width),
      float(cell_y + padding * scale) / float(atlas_height)
    );
    glyph.uv_max = glm::vec2(
      float(cell_x + (padding + 5) * scale) / float(atlas_width),
      float(cell_y + (padding + 7) * scale) / float(atlas_height)
    );
    glyph.size =
      codepoint == ' ' ? glm::vec2 {} : glm::vec2(float(glyph_width), float(glyph_height));
    glyph.bearing = glm::vec2(0.f, -float(glyph_height));
    glyph.advance = float(8 * scale);
    glyphs.emplace(codepoint, glyph);
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto uploaded,
    upload_atlas(resources, std::move(pixels), atlas_width, atlas_height)
  );
  auto impl = std::make_shared<Impl>();
  impl->sampled = uploaded.sampled;
  impl->texture_handles.push_back(uploaded.handle);
  impl->glyphs = std::move(glyphs);
  impl->atlas_extent = { atlas_width, atlas_height };
  impl->ascent = float(7 * scale);
  impl->descent = float(scale);
  impl->line_height = float(9 * scale);
  impl->parsed = true;
  impl->valid = true;
  const auto fallback = impl->glyphs.find('?');
  if (fallback != impl->glyphs.end()) {
    impl->fallback = fallback->second;
  }
  return FontAtlas(std::move(impl));
}

} // namespace hierro
