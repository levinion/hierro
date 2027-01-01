#include "hierro/hierro.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/ui/font.hpp"
#include "hierro/ui/ui_builder.hpp"
#include "hierro/ui/ui_components.hpp"
#include "hierro/ui/ui_canvas.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include "hierro/ui/ui_element.hpp"
#include "hierro/ui/ui_hit_test.hpp"
#include "hierro/ui/ui_layout.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include "hierro/ui/ui_tree.hpp"
#include "hierro_default_font.hpp"
#include <array>
#include <filesystem>
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <string>
#include <string_view>
#include <memory>
#include <utility>
#include <vector>

#include "check.hpp"

namespace {

class TestSurfaceProvider final: public hierro::SurfaceProvider {
public:
  explicit TestSurfaceProvider(float content_scale) : content_scale_(content_scale) {}

  hierro::Extent2D extent() const override {
    return { 800, 600 };
  }

  bool consume_resized() override {
    return false;
  }

  bool is_minimized() const override {
    return false;
  }

  hierro::StatusOr<std::vector<const char*>> vulkan_instance_extensions() const override {
    return std::vector<const char*> {};
  }

  hierro::Status create_vulkan_surface(void*, uint64_t*) const override {
    return hierro::Unsupported("test surface is headless");
  }

  float content_scale() const override {
    return this->content_scale_;
  }

private:
  float content_scale_ = 1.f;
};

hierro::Status setup_ui_world(
  hierro::World& world,
  hierro::Extent2D extent = { 800, 600 },
  float content_scale = 1.f
) {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless(extent));
  world.insert_resource<hierro::RenderDevice>(hierro::RenderDevice { std::move(renderer) });
  world.ensure_resource<hierro::UiDrawQueue>();
  world.ensure_resource<hierro::UiHitTestQueue>();
  world.ensure_resource<hierro::Assets<hierro::TextureAsset>>();
  world.ensure_resource<hierro::Assets<hierro::FontAtlas>>();
  world.ensure_resource<hierro::UiInputCapture>();
  world.ensure_resource<hierro::Input>();
  auto* render = world.try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto font, hierro::FontAtlas::create_builtin_bitmap(render->resources(), 2));
  world.insert_resource<hierro::UiDefaultFont>(hierro::UiDefaultFont { std::move(font) });
  if (content_scale != 1.f) {
    auto provider = std::make_shared<TestSurfaceProvider>(content_scale);
    world.insert_resource<std::shared_ptr<hierro::SurfaceProvider>>(
      std::shared_ptr<hierro::SurfaceProvider>(std::move(provider))
    );
  }
  return hierro::Ok();
}

void clear_ui_frame(hierro::World& world) {
  world.resource<hierro::UiDrawQueue>().clear();
  world.resource<hierro::UiHitTestQueue>().clear();
  world.resource<hierro::UiInputCapture>() = {};
}

hierro::UiDrawList make_list(uint32_t marker) {
  hierro::UiDrawList list;
  list.vertices = {
    { glm::vec2(2.f, 2.f), glm::vec2(0.f), 0xffffffffu },
    { glm::vec2(30.f, 2.f), glm::vec2(1.f, 0.f), 0xffffffffu },
    { glm::vec2(30.f, 30.f), glm::vec2(1.f, 1.f), 0xffffffffu },
  };
  list.indices = { 0, 1, 2 };
  hierro::UiDrawCmd command;
  command.index_count = marker;
  command.scissor = hierro::UiRect { 0, 0, 32, 32 };
  list.commands.push_back(command);
  return list;
}

hierro::Status run_queue_order() {
  hierro::UiDrawQueue queue;
  queue.submit(hierro::ui_layer::kDebug, make_list(50));
  queue.submit(hierro::ui_layer::kBackground, make_list(10));
  queue.submit(hierro::ui_layer::kContent, make_list(20));
  queue.submit(hierro::ui_layer::kOverlay, make_list(40));
  queue.submit(hierro::ui_layer::kContent, make_list(30));
  queue.sort();

  const std::array<int32_t, 5> expected_layers {
    hierro::ui_layer::kBackground, hierro::ui_layer::kContent, hierro::ui_layer::kContent,
    hierro::ui_layer::kOverlay,    hierro::ui_layer::kDebug,
  };
  bool layers_match = queue.batches.size() == expected_layers.size();
  for (size_t i = 0; layers_match && i < expected_layers.size(); ++i) {
    layers_match = queue.batches[i].z_layer == expected_layers[i];
  }
  test::check(layers_match, "UiDrawQueue sorts layers in stable ascending order");
  test::check(
    queue.batches.size() == 5 && queue.batches[1].list.commands.front().index_count == 20
      && queue.batches[2].list.commands.front().index_count == 30,
    "UiDrawQueue preserves same-layer submission order"
  );
  return hierro::Ok();
}

hierro::Status run_sdf_builder() {
  hierro::UiBuilder builder(hierro::ui_layer::kOverlay);
  builder.push_clip(hierro::UiRect { 0, 0, 100, 100 });
  builder.add_rounded_rect(
    hierro::UiRect { 8, 8, 40, 24 },
    glm::vec4(8.f, 6.f, 4.f, 2.f),
    0x336699ccu,
    2.f,
    0xffffffffu
  );
  builder.add_shadow(
    hierro::UiRect { 8, 8, 40, 24 },
    glm::vec4(8.f),
    glm::vec2(0.f, 3.f),
    6.f,
    0x00000080u
  );
  builder.add_image(
    hierro::UiRect { 60, 8, 20, 20 },
    hierro::SampledImage { 7, 9 },
    glm::vec4(4.f),
    0xffffffffu,
    true
  );
  builder.add_rect(hierro::UiRect { 8, 50, 10, 10 }, 0xff0000ffu);
  builder.pop_clip();
  builder.add_rect(hierro::UiRect { 8, 70, 10, 10 }, 0x00ff00ffu);

  const auto& list = builder.list();
  test::check(list.commands.size() == 5, "UiBuilder emits one command per primitive");
  bool flags_ok = list.commands.size() == 5;
  if (flags_ok) {
    const auto rounded_flags = static_cast<uint32_t>(hierro::UiDrawFlags::SdfRoundedRect);
    const auto shadow_flags = static_cast<uint32_t>(hierro::UiDrawFlags::SdfShadow);
    const auto premult_flags = static_cast<uint32_t>(hierro::UiDrawFlags::PremultipliedAlpha);
    flags_ok = (list.commands[0].flags & rounded_flags) != 0u
      && list.commands[0].border_width == 2.f && (list.commands[1].flags & shadow_flags) != 0u
      && list.commands[1].shadow_softness == 6.f && (list.commands[2].flags & rounded_flags) != 0u
      && (list.commands[2].flags & premult_flags) != 0u && list.commands[0].scissor.width == 100u
      && list.commands[4].scissor.width == 0u;
  }
  test::check(flags_ok, "UiBuilder records SDF, shadow, premultiplied flags and clip scopes");
  test::check(
    list.vertices.size() == 20 && list.indices.size() == 30,
    "UiBuilder emits four vertices and six indices per primitive"
  );
  hierro::UiDrawQueue queue;
  builder.submit(queue);
  test::check(
    queue.batches.size() == 1 && queue.batches[0].z_layer == hierro::ui_layer::kOverlay,
    "UiBuilder submits into the requested z layer"
  );
  return hierro::Ok();
}

hierro::Status run_utf8_and_font() {
  const auto decoded = hierro::decode_utf8("A\xE4\xB8\xAD\xF0\x9F\x98\x80");
  test::check(
    decoded.size() == 3 && decoded[0] == 'A' && decoded[1] == 0x4E2Du && decoded[2] == 0x1F600u,
    "UTF-8 decoder handles ASCII and multi-byte scalars"
  );
  const auto invalid = hierro::decode_utf8(std::string_view("\xE2\x28\xA1", 3));
  test::check(
    invalid.size() == 3 && invalid[0] == 0xFFFDu && invalid[1] == '(',
    "UTF-8 decoder replaces malformed sequences without stalling"
  );
  test::check(
    hierro::encode_utf8(U'中') == "\xE4\xB8\xAD" && hierro::encode_utf8(U'文') == "\xE6\x96\x87",
    "encode_utf8 emits canonical UTF-8 bytes"
  );

  constexpr uint32_t W = 8, H = 8;
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  HIERRO_ASSIGN_OR_RETURN(auto atlas, hierro::FontAtlas::create_builtin_bitmap(renderer->resources(), 2));
  test::check(atlas.valid() && atlas.texture().image != UINT32_MAX, "builtin font atlas uploads");
  const auto measured = atlas.measure_text("FPS 60");
  test::check(measured.x > 0.f && measured.y > 0.f, "measure_text returns a non-empty extent");
  bool ascii_complete = true;
  for (uint32_t codepoint = 0x20; codepoint <= 0x7E; ++codepoint) {
    ascii_complete = ascii_complete && atlas.glyph(codepoint) != nullptr;
  }
  test::check(ascii_complete, "builtin font contains every printable ASCII glyph");
  test::check(
    atlas.glyph(':') != atlas.glyph('?') && atlas.glyph('.') != atlas.glyph('?')
      && atlas.glyph('_') != atlas.glyph('?') && atlas.glyph('a') != atlas.glyph('A'),
    "builtin font renders punctuation and lowercase without question-mark fallback"
  );
  const auto builtin_extent = atlas.atlas_extent();
  bool builtin_padding_ok = builtin_extent.width > 0 && builtin_extent.height > 0;
  for (uint32_t codepoint = 0x20; codepoint <= 0x7E; ++codepoint) {
    const auto* glyph = atlas.glyph(codepoint);
    if (!glyph) {
      builtin_padding_ok = false;
      continue;
    }
    const float left = glyph->uv_min.x * float(builtin_extent.width);
    const float top = glyph->uv_min.y * float(builtin_extent.height);
    const uint32_t cell_width = 18;
    const uint32_t cell_height = 22;
    builtin_padding_ok = builtin_padding_ok
      && std::abs(left - (float((codepoint - 0x20u) % 16u) * float(cell_width) + 4.f)) < 0.01f
      && std::abs(top - (float((codepoint - 0x20u) / 16u) * float(cell_height) + 4.f)) < 0.01f;
  }
  test::check(builtin_padding_ok, "builtin glyph UVs stop at the 2px transparent padding");
  if (hierro::ui::kEmbeddedDefaultFontSize > 0u) {
    const auto embedded = std::span<const uint8_t>(
      hierro::ui::kEmbeddedDefaultFont,
      hierro::ui::kEmbeddedDefaultFontSize
    );
    auto ttf = hierro::FontAtlas::load_ttf_memory(renderer->resources(), embedded, 28.f, {}, 0.5f);
    test::check(static_cast<bool>(ttf), "embedded FiraMono TTF loads from memory");
    if (ttf) {
      const std::array<uint32_t, 5> required { 'A', 'g', ':', '.', '_' };
      bool required_ok = true;
      for (const auto codepoint : required) {
        const auto* glyph = ttf->glyph(codepoint);
        required_ok = required_ok && glyph != nullptr && glyph->uv_min.x >= 0.f
          && glyph->uv_min.y >= 0.f && glyph->uv_max.x <= 1.f && glyph->uv_max.y <= 1.f;
      }
      bool no_overlap = true;
      for (uint32_t a = 0x20; a <= 0x7E; ++a) {
        const auto* ga = ttf->glyph(a);
        if (!ga) {
          continue;
        }
        for (uint32_t b = a + 1; b <= 0x7E; ++b) {
          const auto* gb = ttf->glyph(b);
          if (!gb) {
            continue;
          }
          const bool overlap = ga->uv_min.x < gb->uv_max.x && ga->uv_max.x > gb->uv_min.x
            && ga->uv_min.y < gb->uv_max.y && ga->uv_max.y > gb->uv_min.y;
          no_overlap = no_overlap && !overlap;
        }
      }
      test::check(required_ok, "embedded TTF exposes A, g, colon, dot and underscore");
      test::check(no_overlap, "embedded TTF glyph UVs remain inside [0, 1] without overlap");
    }
  }
  const std::array<std::filesystem::path, 8> cjk_font_paths {
    "/System/Library/Fonts/STHeiti Medium.ttc",
    "/System/Library/Fonts/PingFang.ttc",
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJKsc-Regular.otf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
  };
  bool tested_fallback_chain = false;
  for (const auto& cjk_path : cjk_font_paths) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(cjk_path, error) || error) {
      continue;
    }
    auto cjk = hierro::FontAtlas::load_ttf(
      renderer->resources(),
      cjk_path,
      24.f,
      std::array<uint32_t, 1> { 0x4E2Du }
    );
    if (!cjk || !cjk->resolve_glyph(0x4E2Du)) {
      continue;
    }
    auto main = hierro::FontAtlas::load_ttf_memory(
      renderer->resources(),
      std::span<const uint8_t>(
        hierro::ui::kEmbeddedDefaultFont,
        hierro::ui::kEmbeddedDefaultFontSize
      ),
      24.f
    );
    if (!main) {
      continue;
    }
    main->add_fallback(std::move(*cjk));
    const auto mixed = main->layout_text("A中");
    const auto ascii = main->resolve_glyph('A');
    const auto cjk_glyph = main->resolve_glyph(0x4E2Du);
    test::check(
      mixed.glyphs.size() == 2 && ascii && cjk_glyph
        && ascii->texture.image != cjk_glyph->texture.image,
      "font fallback chain resolves mixed ASCII/CJK glyphs from different atlases"
    );
    test::check(
      main->measure_text("A中").x > main->measure_text("A").x,
      "fallback font metrics extend mixed text measurement"
    );

    auto dynamic_fallback = hierro::FontAtlas::load_ttf(renderer->resources(), cjk_path, 24.f);
    if (dynamic_fallback) {
      auto dynamic_main = hierro::FontAtlas::load_ttf_memory(
        renderer->resources(),
        std::span<const uint8_t>(
          hierro::ui::kEmbeddedDefaultFont,
          hierro::ui::kEmbeddedDefaultFontSize
        ),
        24.f
      );
      if (dynamic_main) {
        dynamic_main->add_fallback(std::move(*dynamic_fallback));
        const std::array<uint32_t, 1> requested { 0x6587u };
        const auto ensured = dynamic_main->ensure_codepoints(renderer->resources(), requested);
        test::check(
          ensured && dynamic_main->resolve_glyph(0x6587u).has_value(),
          "on-demand fallback rasterization adds a CJK glyph without startup packing"
        );
      }
    }
    tested_fallback_chain = true;
    break;
  }
  if (!tested_fallback_chain) {
    test::check(true, "no system CJK font available for fallback-chain test");
  }

  const auto wrapped = atlas.measure_text("ABCD", 20.f);
  test::check(wrapped.y > atlas.line_height(), "measure_text wraps at max_width");
  const auto fallback_layout = atlas.layout_text("\xE4\xB8\xAD");
  test::check(
    !fallback_layout.glyphs.empty(),
    "missing Unicode glyphs fall back to the placeholder glyph"
  );
  const std::array<std::filesystem::path, 3> font_paths {
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/System/Library/Fonts/Helvetica.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
  };
  for (const auto& font_path : font_paths) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(font_path, error)) {
      continue;
    }
    const std::array<uint32_t, 1> extra { 0x4E2Du };
    auto loaded = hierro::FontAtlas::load_from_file(renderer->resources(), font_path, 20.f, extra);
    test::check(loaded.has_value(), "FontAtlas loads a TrueType file");
    if (loaded) {
      test::check(loaded->measure_text("Hello").x > 0.f, "TrueType atlas measures Latin text");
    }
    break;
  }
  const auto layout = atlas.layout_text("A\nB");
  test::check(layout.glyphs.size() >= 2, "layout_text produces glyphs");
  test::check(
    layout.size.y >= atlas.line_height() * 1.5f,
    "layout_text accounts for explicit newlines"
  );
  return hierro::Ok();
}

hierro::Status run_hit_testing() {
  hierro::UiHitTestQueue queue;
  queue.submit(
    hierro::UiHitRegion {
      .id = 1,
      .z_layer = hierro::ui_layer::kContent,
      .bounds = { 50, 50, 40, 40 },
      .corner_radii = {},
      .clip = {},
      .opaque_to_pointer = true,
    }
  );
  queue.submit(
    hierro::UiHitRegion {
      .id = 2,
      .z_layer = hierro::ui_layer::kFloating,
      .bounds = { 10, 10, 40, 40 },
      .corner_radii = { 10.f, 10.f, 10.f, 10.f },
      .clip = {},
      .opaque_to_pointer = true,
    }
  );
  queue.submit(
    hierro::UiHitRegion {
      .id = 3,
      .z_layer = hierro::ui_layer::kFloating,
      .bounds = { 20, 20, 20, 20 },
      .corner_radii = {},
      .clip = {},
      .opaque_to_pointer = true,
    }
  );
  queue.submit(
    hierro::UiHitRegion {
      .id = 4,
      .z_layer = hierro::ui_layer::kOverlay,
      .bounds = { 0, 0, 100, 100 },
      .corner_radii = {},
      .clip = { 0, 0, 5, 5 },
      .opaque_to_pointer = true,
    }
  );
  queue.submit(
    hierro::UiHitRegion {
      .id = 5,
      .z_layer = hierro::ui_layer::kCursor,
      .bounds = { 0, 0, 100, 100 },
      .corner_radii = {},
      .clip = {},
      .opaque_to_pointer = false,
    }
  );

  test::check(
    queue.hit_test(glm::vec2(25.f, 25.f)) == 3,
    "same-layer hit testing prefers the newest submission"
  );
  test::check(queue.hit_test(glm::vec2(15.f, 15.f)) == 2, "higher z layer wins over lower layer");
  test::check(
    queue.hit_test(glm::vec2(60.f, 60.f)) == 1,
    "lower layer remains hit outside higher-layer bounds"
  );
  test::check(
    !queue.hit_test(glm::vec2(10.5f, 10.5f)).has_value(),
    "rounded corner outside the SDF does not hit"
  );
  test::check(
    queue.hit_test(glm::vec2(2.f, 2.f)) == 4,
    "clip rectangle allows points inside the region"
  );
  test::check(
    !queue.hit_test(glm::vec2(5.f, 45.f)).has_value(),
    "clip rectangle excludes points outside the region"
  );
  test::check(
    !queue.hit_test(glm::vec2(95.f, 95.f)).has_value(),
    "non-opaque regions do not capture the pointer"
  );
  return hierro::Ok();
}

hierro::Status run_headless_overlay() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { W, H, hierro::Format::eR8G8B8A8Unorm }
  );
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("UI test requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    HIERRO_ASSIGN_OR_RETURN(auto atlas, hierro::FontAtlas::create_builtin_bitmap(render->resources(), 2));
    world.insert_resource<hierro::FontAtlas>(std::move(atlas));
    return hierro::Ok();
  });
  hierro::UiRenderConfig config;
  config.target = hierro::ImageId { 1 };
  app.add_plugin<hierro::UiRenderPlugin>(config);
  app.add_system(hierro::Stage::Update, [](hierro::World& world) {
    const auto* font = world.try_resource<hierro::FontAtlas>();
    if (!font) {
      return;
    }
    hierro::UiBuilder builder(hierro::ui_layer::kOverlay);
    builder.add_shadow(
      hierro::UiRect { 10, 10, 44, 26 },
      glm::vec4(8.f),
      glm::vec2(0.f, 3.f),
      6.f,
      0xff0000ffu
    );
    builder.add_rounded_rect(
      hierro::UiRect { 10, 10, 44, 26 },
      glm::vec4(8.f),
      0x204060ccu,
      1.f,
      0xffffff66u
    );
    builder.add_text(*font, glm::vec2(15.f, 27.f), "FPS 60", 0xffffffffu);
    builder.add_image(
      hierro::UiRect { 42, 8, 16, 16 },
      font->texture(),
      glm::vec4(4.f),
      0xffffffffu,
      true
    );
    builder.submit(world.resource<hierro::UiDrawQueue>());
    world.resource<hierro::UiHitTestQueue>().submit(
      hierro::UiHitRegion {
        .id = 7,
        .z_layer = hierro::ui_layer::kOverlay,
        .bounds = { 4, 4, 48, 32 },
        .corner_radii = glm::vec4(8.f),
        .clip = {},
        .opaque_to_pointer = true,
      }
    );
    world.resource<hierro::Input>().apply(
      hierro::MouseMotionEvent { .dx = 0.f, .dy = 0.f, .x = 20.f, .y = 20.f }
    );
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    app.world().resource<hierro::UiInputCapture>().want_mouse,
    "UiRenderPlugin captures the pointer over opaque hit regions"
  );
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(hierro::ImageId { 1 }));
  uint32_t non_background = 0;
  uint32_t bright_pixels = 0;
  for (size_t i = 0; i + 3 < readback.pixels.size(); i += 4) {
    if (readback.pixels[i] != 0 || readback.pixels[i + 1] != 0 || readback.pixels[i + 2] != 0) {
      ++non_background;
    }
    if (readback.pixels[i] > 180 && readback.pixels[i + 1] > 180 && readback.pixels[i + 2] > 180) {
      ++bright_pixels;
    }
  }
  test::check(non_background > 20, "UiRenderPlugin renders SDF pixels headlessly");
  test::check(bright_pixels > 8, "UiRenderPlugin renders native text pixels headlessly");
  const size_t shadow_index = (size_t(41) * W + 32) * 4;
  test::check(
    readback.pixels[shadow_index] > 5 && readback.pixels[shadow_index + 1] < 20,
    "UiRenderPlugin renders the analytic SDF shadow"
  );
  return hierro::Ok();
}

hierro::Status run_headless_blur() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { W, H, hierro::Format::eR8G8B8A8Unorm }
  );
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("blur test requires RenderPlugin");
    }
    auto& graph = render->graph();
    (void)graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    const auto backdrop = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    world.ensure_resource<hierro::RenderOutputs>().scene_color = backdrop;
    graph.add_pass("blur_backdrop")
      .write_color(
        hierro::ColorAttachment { backdrop, hierro::LoadOp::eClear, { 1.f, 0.1f, 0.05f, 1.f } }
      );
    return hierro::Ok();
  });
  hierro::UiRenderConfig config;
  config.target = hierro::ImageId { 1 };
  app.add_plugin<hierro::UiRenderPlugin>(config);
  app.add_system(hierro::Stage::Update, [](hierro::World& world) {
    hierro::UiBuilder builder(hierro::ui_layer::kOverlay);
    builder.add_backdrop_blur(
      hierro::UiRect { 12, 12, 40, 32 },
      glm::vec4(10.f),
      8.f,
      0xffffffffu,
      1.f,
      0xffffffaau
    );
    builder.submit(world.resource<hierro::UiDrawQueue>());
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(hierro::ImageId { 1 }));
  const size_t center = (size_t(28) * W + 32) * 4;
  test::check(
    readback.pixels[center] > 10 && readback.pixels[center] > readback.pixels[center + 2],
    "Dual-Kawase backdrop blur renders inside its rounded region"
  );
  return hierro::Ok();
}

hierro::Status run_declarative_anchors() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world, { 800, 600 }, 2.f));
  world.spawn(
    hierro::UiNode::anchored(hierro::UiAnchor::TopRight, { 20.f, 18.f }).size(100.f, 40.f)
  );
  world.spawn(
    hierro::UiNode::anchored(hierro::UiAnchor::BottomRight, { 20.f, 20.f }).size(160.f, 90.f)
  );
  world.spawn(hierro::UiNode::anchored(hierro::UiAnchor::Center).size(100.f, 50.f));
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& rects = world.registry().view<hierro::UiComputedRect>();
  hierro::UiRect top_right {};
  hierro::UiRect bottom_right {};
  hierro::UiRect center {};
  for (const auto entity : rects) {
    const auto& rect = rects.get<hierro::UiComputedRect>(entity).physical;
    if (rect.width == 200 && rect.height == 80) {
      top_right = rect;
    } else if (rect.width == 320 && rect.height == 180) {
      bottom_right = rect;
    } else if (rect.width == 200 && rect.height == 100) {
      center = rect;
    }
  }
  test::check(
    top_right == hierro::UiRect { 560, 36, 200, 80 },
    "TopRight anchor uses physical viewport bounds and content scale"
  );
  test::check(
    bottom_right == hierro::UiRect { 440, 380, 320, 180 },
    "BottomRight anchor subtracts the logical right and bottom offsets"
  );
  test::check(
    center == hierro::UiRect { 300, 250, 200, 100 },
    "Center anchor centers the logical node before scaling"
  );
  return hierro::Ok();
}

hierro::Status run_declarative_fit_and_text() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world));
  const auto root = world.spawn(
    hierro::UiNode {}.size(200.f, 80.f).row(10.f).center().pad(hierro::UiEdges::all(20.f))
  );
  const auto label = world.spawn(hierro::UiNode {}, hierro::UiText { "FPS 60" });
  const auto box = world.spawn(hierro::UiNode {}.size(20.f, 20.f));
  world.set_parent(label, root);
  world.set_parent(box, root);

  const auto fit = world.spawn(hierro::UiNode {}.column(4.f).pad(hierro::UiEdges::all(6.f)));
  const auto fit_text = world.spawn(hierro::UiNode {}, hierro::UiText { "HELLO" });
  const auto fit_box = world.spawn(hierro::UiNode {}.size(10.f, 8.f));
  world.set_parent(fit_text, fit);
  world.set_parent(fit_box, fit);

  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& registry = world.registry();
  const auto& label_rect = registry.get<hierro::UiComputedRect>(label).physical;
  const auto& box_rect = registry.get<hierro::UiComputedRect>(box).physical;
  const auto& root_rect = registry.get<hierro::UiComputedRect>(root).physical;
  const auto& fit_rect = registry.get<hierro::UiComputedRect>(fit).physical;
  const auto& font = world.resource<hierro::UiDefaultFont>().font;
  const auto text_extent = font.measure_text("HELLO");
  const float expected_fit_width = std::max(text_extent.x, 10.f) + 12.f;
  const float expected_fit_height = std::max(text_extent.y, font.line_height()) + 8.f + 4.f + 12.f;
  test::check(
    root_rect == hierro::UiRect { 0, 0, 200, 80 },
    "fixed root layout uses the requested logical size"
  );
  test::check(
    label_rect.x == 20 && label_rect.width == uint32_t(std::lround(font.measure_text("FPS 60").x))
      && label_rect.y + int32_t(label_rect.height) <= 60,
    "text nodes inherit row padding and stay vertically centered without clipping"
  );
  test::check(
    box_rect.x == 20 + int32_t(label_rect.width) + 10 && box_rect.y == 30,
    "row gap and centered cross-axis positioning are applied to children"
  );
  test::check(
    fit_rect.width == uint32_t(std::lround(expected_fit_width))
      && fit_rect.height == uint32_t(std::lround(expected_fit_height)),
    "fit() column measures text and children to its intrinsic size"
  );
  test::check(
    label_rect.height >= uint32_t(std::lround(font.line_height())),
    "text layout keeps the complete line height"
  );
  return hierro::Ok();
}

hierro::Status run_handle_first_ui_assets() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world, { 256, 256 }));
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("handle-first UI test requires RenderDevice");
  }

  constexpr std::array<uint8_t, 4> red { 255, 0, 0, 255 };
  std::array<uint8_t, 16> blue {};
  blue.fill(200);
  HIERRO_ASSIGN_OR_RETURN(
    auto red_asset,
    hierro::add_texture(
      world,
      hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, red.data() }
    )
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto blue_asset,
    hierro::add_texture(
      world,
      hierro::TextureDesc { 2, 2, hierro::Format::eR8G8B8A8Unorm, blue.data() }
    )
  );

  auto& texture_assets = world.resource<hierro::Assets<hierro::TextureAsset>>();
  const auto loading_texture = texture_assets.reserve();
  const auto image = world.spawn(
    hierro::UiNode {},
    hierro::UiImage { .texture = loading_texture }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& loading_image_rect = world.registry().get<hierro::UiComputedRect>(image).physical;
  test::check(
    loading_image_rect.width == 0 && loading_image_rect.height == 0,
    "UiImage skips intrinsic sizing while its TextureAsset is loading"
  );

  texture_assets.set(
    loading_texture,
    hierro::TextureAsset { hierro::resolve_texture_handle(world, red_asset), 1, 1,
                           hierro::Format::eR8G8B8A8Unorm, {} }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& loaded_image_rect = world.registry().get<hierro::UiComputedRect>(image).physical;
  test::check(
    loaded_image_rect.width == 1 && loaded_image_rect.height == 1,
    "UiImage resolves a loaded TextureAsset for layout"
  );

  texture_assets.set(
    loading_texture,
    hierro::TextureAsset { hierro::resolve_texture_handle(world, blue_asset), 2, 2,
                           hierro::Format::eR8G8B8A8Unorm, {} }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& reloaded_image_rect = world.registry().get<hierro::UiComputedRect>(image).physical;
  test::check(
    reloaded_image_rect.width == 2 && reloaded_image_rect.height == 2,
    "UiImage picks up a hot-reloaded TextureAsset without component changes"
  );

  auto& fonts = world.resource<hierro::Assets<hierro::FontAtlas>>();
  const auto loading_font = fonts.reserve();
  auto text = hierro::UiText { "HELLO" };
  text.font_handle = loading_font;
  const auto label = world.spawn(hierro::UiNode {}, text);
  const auto& default_font = world.resource<hierro::UiDefaultFont>().font;
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& fallback_rect = world.registry().get<hierro::UiComputedRect>(label).physical;
  test::check(
    fallback_rect.width == uint32_t(std::lround(default_font.measure_text("HELLO").x)),
    "UiText falls back to UiDefaultFont while its FontAtlas asset is loading"
  );

  auto font_a = hierro::FontAtlas::create_builtin_bitmap(render->resources(), 3);
  auto font_b = hierro::FontAtlas::create_builtin_bitmap(render->resources(), 5);
  if (!font_a || !font_b) {
    return hierro::Internal("failed to create builtin font atlases for the UI test");
  }
  fonts.set(loading_font, std::move(*font_a));
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto* first_font = fonts.get(loading_font);
  const auto& first_rect = world.registry().get<hierro::UiComputedRect>(label).physical;
  test::check(
    first_font && first_rect.width == uint32_t(std::lround(first_font->measure_text("HELLO").x)),
    "UiText resolves a loaded FontAtlas for layout"
  );
  const auto first_width = first_rect.width;

  fonts.set(loading_font, std::move(*font_b));
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto* second_font = fonts.get(loading_font);
  const auto& second_rect = world.registry().get<hierro::UiComputedRect>(label).physical;
  test::check(
    second_font && second_rect.width == uint32_t(std::lround(second_font->measure_text("HELLO").x))
      && second_rect.width != first_width,
    "UiText hot reload switches to the latest FontAtlas automatically"
  );
  return hierro::Ok();
}

hierro::Status run_declarative_hidden_subtree() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world));
  auto parent = hierro::UiNode {}.size(100.f, 100.f);
  parent.visible = false;
  const auto parent_entity = world.spawn(parent, hierro::UiStyle::solid(0xff0000ffu, 8.f));
  const auto child_entity = world.spawn(
    hierro::UiNode {}.size(40.f, 40.f),
    hierro::UiStyle::solid(0x00ff00ffu, 4.f),
    hierro::UiInteraction {}
  );
  world.set_parent(child_entity, parent_entity);
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(
    world.resource<hierro::UiDrawQueue>().batches.empty(),
    "hiding a parent suppresses its entire subtree's draw commands"
  );
  test::check(
    world.resource<hierro::UiHitTestQueue>().regions.empty(),
    "hiding a parent suppresses its entire subtree's hit regions"
  );
  test::check(
    !world.registry().get<hierro::UiInteraction>(child_entity).hovered,
    "hidden subtrees reset interaction state"
  );
  return hierro::Ok();
}

hierro::Status run_declarative_interaction() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world, { 200, 200 }));
  const auto low = world.spawn(
    hierro::UiNode {}.size(100.f, 100.f).layer(hierro::ui_layer::kContent),
    hierro::UiStyle::solid(0xff000080u),
    hierro::UiInteraction {}
  );
  const auto high = world.spawn(
    hierro::UiNode {}.size(50.f, 50.f).layer(hierro::ui_layer::kOverlay),
    hierro::UiStyle::solid(0x00ff0080u),
    hierro::UiInteraction {}
  );
  auto& input = world.resource<hierro::Input>();
  input.apply(hierro::MouseMotionEvent { .x = 10.f, .y = 10.f });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(
    world.registry().get<hierro::UiInteraction>(high).hovered
      && !world.registry().get<hierro::UiInteraction>(low).hovered,
    "the highest z-layer interaction wins hovering"
  );
  test::check(
    world.resource<hierro::UiInputCapture>().want_mouse,
    "a hovered blocking UI node captures the pointer"
  );

  input.begin_frame();
  input.apply(
    hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Pressed,
    }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& pressed = world.registry().get<hierro::UiInteraction>(high);
  test::check(
    pressed.pressed && pressed.just_clicked,
    "left press updates hovered interaction state"
  );

  input.begin_frame();
  input.apply(
    hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Released,
    }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& released = world.registry().get<hierro::UiInteraction>(high);
  test::check(
    !released.pressed && released.just_clicked,
    "left release reports a click without leaving pressed set"
  );
  return hierro::Ok();
}

hierro::Status run_declarative_headless_render() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { W, H, hierro::Format::eR8G8B8A8Unorm }
  );
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("declarative UI test requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  hierro::UiRenderConfig config;
  config.target = hierro::ImageId { 1 };
  app.add_plugin<hierro::UiRenderPlugin>(config);
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(
      hierro::UiNode::anchored(hierro::UiAnchor::TopLeft, { 8.f, 8.f }).size(48.f, 28.f),
      hierro::UiStyle::solid(0x204060ffu, 6.f),
      hierro::UiText { "OK" },
      hierro::UiInteraction {}
    );
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(hierro::ImageId { 1 }));
  uint32_t non_background = 0;
  uint32_t bright_pixels = 0;
  for (size_t i = 0; i + 3 < readback.pixels.size(); i += 4) {
    if (readback.pixels[i] != 0 || readback.pixels[i + 1] != 0 || readback.pixels[i + 2] != 0) {
      ++non_background;
    }
    if (readback.pixels[i] > 180 && readback.pixels[i + 1] > 180 && readback.pixels[i + 2] > 180) {
      ++bright_pixels;
    }
  }
  test::check(
    app.world().has_resource<hierro::UiDefaultFont>(),
    "UiRenderPlugin installs a default font"
  );
  if (hierro::ui::kEmbeddedDefaultFontSize > 0u) {
    const auto extent = app.world().resource<hierro::UiDefaultFont>().font.atlas_extent();
    test::check(
      extent.width == 512 && extent.height == 512,
      "UiRenderPlugin prefers the embedded FiraMono TTF atlas"
    );
  }
  test::check(non_background > 100, "declarative UI nodes render through UiBuilder");
  test::check(bright_pixels > 8, "declarative UI text renders through the default font");

  auto& input = app.world().resource<hierro::Input>();
  input.apply(hierro::MouseMotionEvent { .x = 10.f, .y = 10.f });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    app.world().resource<hierro::UiInputCapture>().want_mouse,
    "hovering a native UI node captures the pointer"
  );
  input.apply(hierro::MouseMotionEvent { .x = 200.f, .y = 200.f });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    !app.world().resource<hierro::UiInputCapture>().want_mouse,
    "UiInputCapture resets on the first frame after leaving the UI"
  );
  return hierro::Ok();
}

hierro::Status run_ui_scroll_container() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world, { 300, 200 }));
  const auto root = world.spawn(hierro::UiNode {}.size(100.f, 100.f), hierro::UiScroll {});
  const auto first = world.spawn(hierro::UiNode {}.size(100.f, 60.f));
  const auto second = world.spawn(hierro::UiNode {}.size(100.f, 60.f));
  world.set_parent(first, root);
  world.set_parent(second, root);

  auto& input = world.resource<hierro::Input>();
  input.apply(hierro::MouseMotionEvent { .x = 10.f, .y = 10.f });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  auto& scroll = world.registry().get<hierro::UiScroll>(root);
  test::check(scroll.content_height == 120.f, "UiScroll measures its child content height");
  test::check(scroll.offset_y == 0.f, "UiScroll starts at the top");
  test::check(
    world.registry().get<hierro::UiComputedRect>(first).physical.y == 0,
    "UiScroll content starts at the viewport top"
  );

  input.begin_frame();
  input.apply(hierro::MouseScrollEvent { .dy = -1.f });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(scroll.offset_y == 20.f, "UiScroll applies and clamps the wheel offset");
  test::check(
    world.registry().get<hierro::UiComputedRect>(first).physical.y == -20
      && world.registry().get<hierro::UiComputedRect>(second).physical.y == 40,
    "UiScroll shifts child layout by the clamped logical offset"
  );
  test::check(
    world.resource<hierro::UiInputCapture>().want_mouse,
    "hovering a UiScroll container captures the mouse"
  );

  input.begin_frame();
  input.apply(hierro::MouseScrollEvent { .dy = 1.f });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(scroll.offset_y == 0.f, "UiScroll returns to the top when scrolling up");

  input.apply(hierro::MouseMotionEvent { .x = 250.f, .y = 150.f });
  input.begin_frame();
  input.apply(hierro::MouseScrollEvent { .dy = -1.f });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(scroll.offset_y == 0.f, "UiScroll ignores wheel input outside its bounds");
  return hierro::Ok();
}

hierro::Status run_ui_text_input() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world, { 400, 400 }));
  const auto entity = world.spawn(
    hierro::UiNode::anchored(hierro::UiAnchor::TopLeft, { 20.f, 20.f }).size(240.f, 30.f),
    hierro::UiTextInput { .placeholder = "Type here", .max_length = 64 }
  );
  auto& input = world.resource<hierro::Input>();
  input.begin_frame();
  input.apply(hierro::MouseMotionEvent { .x = 30.f, .y = 30.f });
  input.apply(
    hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Pressed,
    }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto& focus = world.resource<hierro::UiFocusState>();
  test::check(
    focus.focused == entity && world.registry().get<hierro::UiTextInput>(entity).focused,
    "clicking UiTextInput focuses it"
  );
  test::check(
    world.resource<hierro::UiInputCapture>().want_keyboard,
    "focused UiTextInput requests keyboard capture"
  );

  input.begin_frame();
  input.apply(hierro::TextInputEvent { .codepoint = U'中' });
  input.apply(hierro::TextInputEvent { .codepoint = U'文' });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  auto& text_input = world.registry().get<hierro::UiTextInput>(entity);
  const auto decoded = hierro::decode_utf8(text_input.value);
  test::check(
    decoded.size() == 2 && decoded[0] == 0x4E2Du && decoded[1] == 0x6587u,
    "focused UiTextInput inserts UTF-8 text input codepoints"
  );

  input.begin_frame();
  input.apply(
    hierro::KeyEvent {
      .key = hierro::Key::Backspace,
      .state = hierro::ButtonState::Pressed,
    }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto after_backspace = hierro::decode_utf8(text_input.value);
  test::check(
    after_backspace.size() == 1 && after_backspace[0] == 0x4E2Du,
    "UiTextInput backspace removes one complete UTF-8 scalar"
  );

  auto& clipboard = world.ensure_resource<hierro::Clipboard>();
  clipboard.write("\xE6\x96\x87");
  input.begin_frame();
  input.apply(
    hierro::KeyEvent { .key = hierro::Key::LeftControl, .state = hierro::ButtonState::Pressed }
  );
  input.apply(hierro::KeyEvent { .key = hierro::Key::V, .state = hierro::ButtonState::Pressed });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto after_paste = hierro::decode_utf8(text_input.value);
  test::check(
    after_paste.size() == 2 && after_paste[0] == 0x4E2Du && after_paste[1] == 0x6587u,
    "UiTextInput pastes UTF-8 from the clipboard at the cursor"
  );

  clipboard.write("");
  input.begin_frame();
  input.apply(hierro::KeyEvent { .key = hierro::Key::C, .state = hierro::ButtonState::Pressed });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(
    clipboard.read() == text_input.value,
    "UiTextInput copies its focused value to the clipboard"
  );
  return hierro::Ok();
}

hierro::Status run_pointer_event_bubbling() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world, { 200, 200 }));
  const auto parent = world.spawn(hierro::UiNode {}.size(100.f, 100.f));
  const auto child = world.spawn(
    hierro::UiNode {}.size(40.f, 40.f),
    hierro::UiInteraction {}
  );
  world.set_parent(child, parent);

  std::vector<std::string> calls;
  std::vector<glm::vec2> positions;
  const auto observe_pair = [&](auto tag, std::string_view child_label, std::string_view parent_label) {
    using Event = std::decay_t<decltype(tag)>;
    const std::string child_name(child_label);
    const std::string parent_name(parent_label);
    world.observe_entity<Event>(
      child,
      [&, child_name](hierro::World&, hierro::Trigger<Event>& ctx) {
        calls.push_back(child_name);
        positions.push_back(ctx.event.hit.screen_position);
      }
    );
    world.observe_entity<Event>(
      parent,
      [&, parent_name](hierro::World&, const Event& event) {
        calls.push_back(parent_name);
        positions.push_back(event.hit.screen_position);
      }
    );
  };
  observe_pair(hierro::PointerEnter {}, "child_enter", "parent_enter");
  observe_pair(hierro::PointerLeave {}, "child_leave", "parent_leave");
  observe_pair(hierro::PointerDown {}, "child_down", "parent_down");
  observe_pair(hierro::PointerUp {}, "child_up", "parent_up");
  observe_pair(hierro::PointerClick {}, "child_click", "parent_click");

  auto& input = world.resource<hierro::Input>();
  input.begin_frame();
  input.apply(hierro::MouseMotionEvent { .x = 10.f, .y = 10.f });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(
    calls == std::vector<std::string> { "child_enter", "parent_enter" }
      && positions.size() == 2 && positions[0] == glm::vec2(10.f, 10.f)
      && positions[1] == glm::vec2(10.f, 10.f),
    "PointerEnter bubbles from hovered child to parent"
  );

  calls.clear();
  positions.clear();
  input.begin_frame();
  input.apply(
    hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Pressed,
    }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(
    calls
      == std::vector<std::string> {
        "child_down", "parent_down", "child_click", "parent_click",
      },
    "PointerDown and PointerClick bubble in order on pointer press"
  );

  calls.clear();
  input.begin_frame();
  input.apply(
    hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Released,
    }
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(
    calls
      == std::vector<std::string> {
        "child_up", "parent_up", "child_click", "parent_click",
      },
    "PointerUp and PointerClick bubble in order on pointer release"
  );

  calls.clear();
  positions.clear();
  input.begin_frame();
  input.apply(hierro::MouseMotionEvent { .x = 150.f, .y = 150.f });
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  test::check(
    calls == std::vector<std::string> { "child_leave", "parent_leave" }
      && positions.size() == 2 && positions[0] == glm::vec2(150.f, 150.f),
    "PointerLeave bubbles when the pointer leaves the UI node"
  );

  hierro::World stop_world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(stop_world, { 200, 200 }));
  const auto stop_parent = stop_world.spawn(hierro::UiNode {}.size(100.f, 100.f));
  const auto stop_child = stop_world.spawn(
    hierro::UiNode {}.size(40.f, 40.f),
    hierro::UiInteraction {}
  );
  stop_world.set_parent(stop_child, stop_parent);
  int stop_child_clicks = 0;
  int stop_parent_clicks = 0;
  stop_world.observe_entity<hierro::PointerClick>(
    stop_child,
    [&](hierro::World&, hierro::Trigger<hierro::PointerClick>& ctx) {
      ++stop_child_clicks;
      ctx.stop_propagation();
    }
  );
  stop_world.observe_entity<hierro::PointerClick>(
    stop_parent,
    [&](hierro::World&, const hierro::PointerClick&) { ++stop_parent_clicks; }
  );
  auto& stop_input = stop_world.resource<hierro::Input>();
  stop_input.begin_frame();
  stop_input.apply(hierro::MouseMotionEvent { .x = 10.f, .y = 10.f });
  clear_ui_frame(stop_world);
  hierro::update_ui_tree(stop_world);
  stop_input.begin_frame();
  stop_input.apply(
    hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Pressed,
    }
  );
  clear_ui_frame(stop_world);
  hierro::update_ui_tree(stop_world);
  test::check(
    stop_child_clicks == 1 && stop_parent_clicks == 0,
    "stop_propagation prevents parent UI nodes from receiving PointerClick"
  );

  hierro::World despawn_world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(despawn_world, { 200, 200 }));
  const auto despawn_parent = despawn_world.spawn(hierro::UiNode {}.size(100.f, 100.f));
  const auto despawn_child = despawn_world.spawn(
    hierro::UiNode {}.size(40.f, 40.f),
    hierro::UiInteraction {}
  );
  despawn_world.set_parent(despawn_child, despawn_parent);
  bool despawned_from_observer = false;
  int skipped_clicks = 0;
  despawn_world.observe_entity<hierro::PointerDown>(
    despawn_child,
    [&](hierro::World& target, hierro::Trigger<hierro::PointerDown>& ctx) {
      despawned_from_observer = target.valid(ctx.current);
      target.despawn(ctx.current);
    }
  );
  despawn_world.observe_entity<hierro::PointerClick>(
    despawn_child,
    [&](hierro::World&, const hierro::PointerClick&) { ++skipped_clicks; }
  );
  auto& despawn_input = despawn_world.resource<hierro::Input>();
  despawn_input.begin_frame();
  despawn_input.apply(hierro::MouseMotionEvent { .x = 10.f, .y = 10.f });
  clear_ui_frame(despawn_world);
  hierro::update_ui_tree(despawn_world);
  despawn_input.begin_frame();
  despawn_input.apply(
    hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Pressed,
    }
  );
  clear_ui_frame(despawn_world);
  hierro::update_ui_tree(despawn_world);
  test::check(
    despawned_from_observer && !despawn_world.registry().valid(despawn_child)
      && skipped_clicks == 0,
    "UI pointer observers can despawn nodes safely without stale event dispatch"
  );
  return hierro::Ok();
}

hierro::Status run_ui_tree_plugin_cpu_only() {
  hierro::App app;
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::UiTreePlugin>();
  app.insert_resource<hierro::UiViewport>(
    hierro::UiViewport {
      .physical_extent = { 400, 200 },
      .content_scale = 2.f,
    }
  );
  const auto node = app.world().spawn(
    hierro::UiNode::anchored(hierro::UiAnchor::TopLeft, { 10.f, 20.f }).size(40.f, 20.f),
    hierro::UiStyle::solid(0xff0000ffu, 6.f),
    hierro::UiInteraction {}
  );
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto& world = app.world();
  world.resource<hierro::Input>().apply(hierro::MouseMotionEvent { .x = 30.f, .y = 30.f });
  test::check(
    !world.has_resource<hierro::RenderDevice>()
      && !world.has_resource<std::shared_ptr<hierro::SurfaceProvider>>(),
    "UiTreePlugin runs without RenderDevice or SurfaceProvider"
  );
  test::check(
    world.has_resource<hierro::UiViewport>() && world.has_resource<hierro::UiDrawQueue>()
      && world.has_resource<hierro::UiHitTestQueue>()
      && world.has_resource<hierro::UiInputCapture>()
      && world.has_resource<hierro::UiFocusState>(),
    "UiTreePlugin registers the CPU UI tree resources"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& rect = world.registry().get<hierro::UiComputedRect>(node).physical;
  test::check(
    rect.x == 20 && rect.y == 40 && rect.width == 80 && rect.height == 40,
    "UiViewport physical extent and content scale drive pure CPU layout"
  );
  test::check(
    !world.resource<hierro::UiDrawQueue>().batches.empty()
      && !world.resource<hierro::UiDrawQueue>().batches.front().list.commands.empty(),
    "UiTreePlugin emits layout draw commands into UiDrawQueue without a renderer"
  );
  test::check(
    world.resource<hierro::UiInputCapture>().want_mouse
      && world.registry().get<hierro::UiInteraction>(node).hovered,
    "UiViewport content scale drives pointer hit testing and capture in UiTreePlugin"
  );
  return hierro::Ok();
}

hierro::Status run_ui_canvas_bridge() {
  constexpr uint32_t W = 96;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { W, H, hierro::Format::eR8G8B8A8Unorm }
  );
  app.add_plugin<hierro::UiTreePlugin>();
  app.insert_resource<hierro::UiViewport>(
    hierro::UiViewport { .physical_extent = { W, H }, .content_scale = 1.f }
  );
  hierro::ImageId target {};
  std::unique_ptr<hierro::Canvas2D> canvas;
  bool pass_installed = false;
  app.add_system(hierro::Stage::Startup, [&](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("ui canvas bridge test requires RenderDevice");
    }
    target = render->graph().add_color_target(
      hierro::Format::eR8G8B8A8Unorm,
      { W, H }
    );
    HIERRO_ASSIGN_OR_RETURN(
      auto font,
      hierro::FontAtlas::create_builtin_bitmap(render->resources(), 2)
    );
    world.insert_resource<hierro::UiDefaultFont>(hierro::UiDefaultFont { std::move(font) });
    hierro::ui::card(world)
      .anchor(hierro::UiAnchor::TopLeft, { 8.f, 8.f })
      .size(80.f, 48.f)
      .with_children([](hierro::ui::UiChildren& children) {
        children.text("HI", hierro::Color::white(), 2.f);
      });
    canvas = std::make_unique<hierro::Canvas2D>(render->get_renderer());
    auto& pass = render->graph()
                   .add_pass("ui_canvas_bridge")
                   .write_color(
                     hierro::ColorAttachment {
                       target,
                       hierro::LoadOp::eClear,
                       { 0.f, 0.f, 0.f, 0.f },
                     }
                   );
    auto* world_ptr = &world;
    auto* canvas_ptr = canvas.get();
    pass.on_execute([world_ptr, canvas_ptr](hierro::RenderContext& ctx) -> hierro::Status {
      hierro::submit_ui_to_canvas(
        world_ptr->resource<hierro::UiDrawQueue>(),
        *canvas_ptr,
        { W, H }
      );
      return canvas_ptr->flush(ctx);
    });
    pass_installed = true;
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    !app.has_plugin<hierro::UiRenderPlugin>(),
    "ui canvas bridge runs without UiRenderPlugin"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    pass_installed && target != hierro::ImageId{},
    "ui canvas bridge installs its headless canvas pass"
  );
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
  uint32_t non_zero = 0;
  uint32_t bright = 0;
  for (size_t i = 0; i + 3 < readback.pixels.size(); i += 4) {
    if (
      readback.pixels[i] != 0 || readback.pixels[i + 1] != 0 || readback.pixels[i + 2] != 0
    ) {
      ++non_zero;
    }
    if (readback.pixels[i] > 180 && readback.pixels[i + 1] > 180 && readback.pixels[i + 2] > 180) {
      ++bright;
    }
  }
  test::check(
    non_zero > 20 && bright > 0,
    "UiDrawQueue submits card and text commands through Canvas2D"
  );
  return hierro::Ok();
}

hierro::Status run_ui_text_bind() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_ui_world(world, { 320, 180 }));
  world.insert_resource<std::string>("A");
  const auto node = world.spawn(hierro::UiNode {});
  world.emplace<hierro::UiTextBind>(
    node,
    hierro::UiTextBind { [](const hierro::World& current) {
      const auto* label = current.try_resource<std::string>();
      return hierro::format("{}", label ? *label : std::string {});
    } }
  );
  test::check(
    !world.registry().all_of<hierro::UiText>(node),
    "UiTextBind nodes do not require a pre-existing UiText component"
  );
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto* text = world.registry().try_get<hierro::UiText>(node);
  const auto first_rect = world.registry().get<hierro::UiComputedRect>(node).physical;
  test::check(
    text && text->text == "A",
    "UiTextBind creates UiText and evaluates on the first layout pass"
  );
  world.resource<std::string>() = "WWW";
  clear_ui_frame(world);
  hierro::update_ui_tree(world);
  const auto* updated = world.registry().try_get<hierro::UiText>(node);
  const auto second_rect = world.registry().get<hierro::UiComputedRect>(node).physical;
  test::check(
    updated && updated->text == "WWW" && second_rect.width > first_rect.width,
    "UiTextBind updates UiText before layout measurement on resource changes"
  );
  return hierro::Ok();
}

hierro::Status run_ui_element_fluent_api() {
  hierro::App app;
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::UiTreePlugin>();
  app.insert_resource<hierro::UiViewport>(
    hierro::UiViewport { .physical_extent = { 400, 300 }, .content_scale = 1.f }
  );
  int clicks = 0;
  int simple_clicks = 0;
  entt::entity root_entity = entt::null;
  entt::entity button_entity = entt::null;
  app.add_system(hierro::Stage::Startup, [&](hierro::World& world) {
    auto root = hierro::ui::column(world, 8.f);
    root_entity = root.entity();
    root.with_children([&](hierro::ui::UiChildren& children) {
      children.text("Title");
      auto button = children.button("Click me");
      button.on_click(
        [&](hierro::World&, const hierro::PointerClick&) { ++clicks; }
      );
      button.on_click([&] { ++simple_clicks; });
      button_entity = button.entity();
    });
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& world = app.world();
  const auto* children = world.registry().try_get<hierro::Children>(root_entity);
  const auto* parent = world.registry().try_get<hierro::Parent>(button_entity);
  const auto* button_style = world.registry().try_get<hierro::UiStyle>(button_entity);
  const auto* button_text = world.registry().try_get<hierro::UiText>(button_entity);
  const auto* interaction = world.registry().try_get<hierro::UiInteraction>(button_entity);
  test::check(
    children && children->entities.size() == 2 && parent && parent->entity == root_entity
      && button_style && button_style->fill != 0u && button_text && button_text->text == "Click me"
      && interaction && interaction->block_pointer,
    "ui::column with_children and ui::button build a real ECS hierarchy"
  );
  const auto rect = world.registry().get<hierro::UiComputedRect>(button_entity).physical;
  const glm::vec2 center(
    float(rect.x) + float(rect.width) * 0.5f,
    float(rect.y) + float(rect.height) * 0.5f
  );
  world.resource<hierro::Events<hierro::MouseMotionEvent>>().send(
    hierro::MouseMotionEvent { .x = center.x, .y = center.y }
  );
  world.resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Pressed,
    }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    clicks > 0 && simple_clicks > 0
      && world.registry().get<hierro::UiInteraction>(button_entity).hovered,
    "ui::button on_click receives bubbled PointerClick through the UI tree"
  );
  auto transient_element = hierro::ui::box(world).transient();
  test::check(
    world.registry().all_of<hierro::Transient>(transient_element.entity())
      && transient_element.mut().has<hierro::UiNode>(),
    "UiElement exposes its underlying ECS entity and Transient tag"
  );
  auto colored = hierro::ui::box(world)
                   .bg(hierro::Color::white())
                   .border(1.f, hierro::Color::black())
                   .text("Colored", hierro::Color::from_rgba8(0x11223344u));
  const auto* colored_style = world.registry().try_get<hierro::UiStyle>(colored.entity());
  const auto* colored_text = world.registry().try_get<hierro::UiText>(colored.entity());
  test::check(
    colored_style && colored_style->fill == 0xffffffffu
      && colored_style->border_color == 0x000000ffu && colored_text
      && colored_text->color == 0x11223344u
      && hierro::UiStyle::solid(hierro::Color::white()).fill == 0xffffffffu,
    "UI style and text Color overloads forward to rgba8 values"
  );
  int empty_clicks = 0;
  hierro::ui::UiElement empty;
  empty.bg(0x112233ffu).text("ignored").interactive().on_click([&] { ++empty_clicks; });
  test::check(
    !empty.valid() && empty.entity() == entt::null && empty_clicks == 0,
    "default-constructed UiElement chained calls are safe no-ops"
  );
  return hierro::Ok();
}

} // namespace

int suite_ui() {
  HIERRO_EXIT_IF_ERROR(run_queue_order());
  HIERRO_EXIT_IF_ERROR(run_sdf_builder());
  HIERRO_EXIT_IF_ERROR(run_utf8_and_font());
  HIERRO_EXIT_IF_ERROR(run_hit_testing());
  HIERRO_EXIT_IF_ERROR(run_headless_overlay());
  HIERRO_EXIT_IF_ERROR(run_headless_blur());
  HIERRO_EXIT_IF_ERROR(run_declarative_anchors());
  HIERRO_EXIT_IF_ERROR(run_declarative_fit_and_text());
  HIERRO_EXIT_IF_ERROR(run_handle_first_ui_assets());
  HIERRO_EXIT_IF_ERROR(run_declarative_hidden_subtree());
  HIERRO_EXIT_IF_ERROR(run_declarative_interaction());
  HIERRO_EXIT_IF_ERROR(run_declarative_headless_render());
  HIERRO_EXIT_IF_ERROR(run_ui_scroll_container());
  HIERRO_EXIT_IF_ERROR(run_ui_text_input());
  HIERRO_EXIT_IF_ERROR(run_pointer_event_bubbling());
  HIERRO_EXIT_IF_ERROR(run_ui_tree_plugin_cpu_only());
  HIERRO_EXIT_IF_ERROR(run_ui_canvas_bridge());
  HIERRO_EXIT_IF_ERROR(run_ui_text_bind());
  HIERRO_EXIT_IF_ERROR(run_ui_element_fluent_api());
  return 0;
}
