#include "hierro/ui/ui_render_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/core/assets.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/surface_provider.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/ui/ui_components.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include "hierro/ui/ui_hit_test.hpp"
#include "hierro/ui/ui_tree.hpp"
#include "hierro_default_font.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <system_error>
#include <cstddef>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace detail {
  void hierro_embedded_shaders_hierro_ui();
}

namespace {
  struct alignas(16) UiPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    glm::vec2 screen_size { 1.f };
    uint32_t texture = UINT32_MAX;
    uint32_t sampler = UINT32_MAX;
    uint32_t flags = 0;
    int32_t vertex_offset = 0;
    alignas(16) glm::vec4 rect_bounds { 0.f };
    glm::vec4 corner_radii { 0.f };
    glm::vec4 border_color { 0.f };
    float border_width = 0.f;
    float shadow_softness = 0.f;
    float pad0 = 0.f;
    float pad1 = 0.f;
  };

  static_assert(sizeof(UiPush) == 112);

  struct BlurPush {
    uint32_t src_tex = UINT32_MAX;
    uint32_t src_samp = UINT32_MAX;
    glm::vec2 texel_size { 0.f };
    uint32_t mode = 0;
    uint32_t pad0 = 0;
  };

  static_assert(sizeof(BlurPush) == 24);

  uint32_t pack_rgba(uint32_t rgba) {
    return ((rgba >> 24) & 0xffu) | (((rgba >> 16) & 0xffu) << 8) | (((rgba >> 8) & 0xffu) << 16)
      | ((rgba & 0xffu) << 24);
  }
} // namespace

struct UiRenderPlugin::State {
  Pass* blur_down = nullptr;
  Pass* blur_mid = nullptr;
  Pass* blur_up = nullptr;
  ImageId blur_source = INVALID_IMAGE_ID;
  ImageId blur_src = INVALID_IMAGE_ID;
  ImageId blur_mid_image = INVALID_IMAGE_ID;
  ImageId blur_out = INVALID_IMAGE_ID;
};

UiRenderPlugin::UiRenderPlugin(UiRenderConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {
  detail::hierro_embedded_shaders_hierro_ui();
}

UiRenderPlugin::~UiRenderPlugin() = default;

std::string_view UiRenderPlugin::name() const {
  return "ui_render";
}

std::optional<std::string_view> UiRenderPlugin::slot() const {
  return "ui_renderer";
}

std::vector<PluginId> UiRenderPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>() };
}

std::vector<std::string_view> UiRenderPlugin::after_slots() const {
  return { "main_renderer", "skybox", "anti_aliasing", "post_process", "secondary_camera" };
}

hierro::Status UiRenderPlugin::build(App& app) {
  app.world().ensure_resource<UiDrawQueue>();
  app.world().ensure_resource<Assets<FontAtlas>>();
  if (auto* server = app.world().try_resource<AssetServer>(); server) {
    const float pixel_height = std::max(this->config_.font_size, 1.f);
    server->register_loader<FontAtlas, FontAtlas>(
      { ".ttf", ".otf" },
      [pixel_height](const std::filesystem::path& path) -> hierro::StatusOr<FontAtlas> {
        return FontAtlas::parse_file(path, pixel_height);
      },
      [](World& world, FontAtlas&& parsed, Handle<FontAtlas> handle)
        -> hierro::StatusOr<FontAtlas> {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::FailedPrecondition("FontAtlas commit requires RenderDevice");
        }
        auto& resources = render->resources();
        HIERRO_RETURN_IF_ERROR(parsed.upload(resources));
        if (auto* assets = world.try_resource<Assets<FontAtlas>>(); assets) {
          if (auto* previous = assets->get(handle); previous) {
            previous->release_textures(resources);
          }
        }
        return std::move(parsed);
      }
    );
  }
  app.world().ensure_resource<UiInputCapture>();
  app.world().ensure_resource<UiHitTestQueue>();
  app.world().ensure_resource<UiFocusState>();
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render || world.has_resource<UiDefaultFont>()) {
      return hierro::Ok();
    }
    auto content_scale = 1.f;
    if (
      auto* surface = world.try_resource<std::shared_ptr<SurfaceProvider>>(); surface && *surface
    ) {
      content_scale = std::max((*surface)->content_scale(), 0.0001f);
    }
    std::optional<FontAtlas> selected;
    if (!this->config_.font_path.empty()) {
      std::error_code error;
      if (std::filesystem::is_regular_file(this->config_.font_path, error) && !error) {
        auto ttf = FontAtlas::load_ttf(
          render->resources(),
          this->config_.font_path,
          std::max(this->config_.font_size, 1.f) * content_scale,
          {},
          1.f / content_scale
        );
        if (ttf) {
          selected.emplace(std::move(*ttf));
        }
      }
    }
    if (!selected && ui::kEmbeddedDefaultFontSize > 0u) {
      const auto embedded =
        std::span<const uint8_t>(ui::kEmbeddedDefaultFont, ui::kEmbeddedDefaultFontSize);
      auto ttf = FontAtlas::load_ttf_memory(
        render->resources(),
        embedded,
        std::max(this->config_.font_size, 1.f) * content_scale,
        {},
        1.f / content_scale
      );
      if (ttf) {
        selected.emplace(std::move(*ttf));
      }
    }
    if (!selected) {
      auto builtin = FontAtlas::create_builtin_bitmap(render->resources(), 1);
      if (!builtin) {
        return std::unexpected(builtin.error());
      }
      selected.emplace(std::move(*builtin));
    }
    for (const auto& fallback_path : this->config_.fallback_font_paths) {
      std::error_code error;
      if (!std::filesystem::is_regular_file(fallback_path, error) || error) {
        continue;
      }
      auto fallback = FontAtlas::load_ttf(
        render->resources(),
        fallback_path,
        std::max(this->config_.font_size, 1.f) * content_scale,
        {},
        1.f / content_scale
      );
      if (fallback) {
        selected->add_fallback(std::move(*fallback));
      }
    }
    world.insert_resource<UiDefaultFont>(UiDefaultFont { std::move(*selected) });
    return hierro::Ok();
  });
  app.add_system(Stage::First, [](World& world) {
    world.resource<UiDrawQueue>().clear();
    world.resource<UiHitTestQueue>().clear();
    if (auto* capture = world.try_resource<UiInputCapture>(); capture) {
      capture->want_mouse = false;
      const auto* focus = world.try_resource<UiFocusState>();
      capture->want_keyboard = focus && focus->focused != entt::null;
    }
  });
  app.add_system(Stage::PostUpdate, [](World& world) { update_ui_tree(world); });
  app.add_system(Stage::PostUpdate, [](World& world) {
    auto* input = world.try_resource<Input>();
    auto* hits = world.try_resource<UiHitTestQueue>();
    auto* capture = world.try_resource<UiInputCapture>();
    float content_scale = 1.f;
    if (
      auto* surface = world.try_resource<std::shared_ptr<SurfaceProvider>>(); surface && *surface
    ) {
      content_scale = std::max((*surface)->content_scale(), 0.0001f);
    }
    if (
      input && hits && capture
      && hits->hit_test(input->mouse_position() * content_scale).has_value()
    ) {
      capture->want_mouse = true;
    }
  });
  app.add_system(Stage::PostUpdate, [this](World& world) {
    if (!this->state_) {
      return;
    }
    const auto* queue = world.try_resource<UiDrawQueue>();
    const bool enabled =
      this->state_->blur_out != INVALID_IMAGE_ID && queue && !queue->blur_regions.empty();
    if (this->state_->blur_down) {
      this->state_->blur_down->set_enabled(enabled);
    }
    if (this->state_->blur_mid) {
      this->state_->blur_mid->set_enabled(enabled);
    }
    if (this->state_->blur_up) {
      this->state_->blur_up->set_enabled(enabled);
    }
  });
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto* world_ptr = &world;

    const auto resolve_blur_source = [&](std::string_view name) -> ImageId {
      if (name.empty()) {
        return INVALID_IMAGE_ID;
      }
      const auto image = graph.find_image(name);
      if (
        !image || *image == SWAPCHAIN_ID || *image == this->config_.target
        || graph.image_samples(*image) != SampleCount::e1
      ) {
        return INVALID_IMAGE_ID;
      }
      return *image;
    };
    const std::array<std::string_view, 4> blur_candidates {
      this->config_.blur_input_name,
      this->config_.blur_fallback_input_name,
      "scene2d.final_color",
      "scene2d.hdr",
    };
    ImageId blur_source = INVALID_IMAGE_ID;
    for (const auto name : blur_candidates) {
      blur_source = resolve_blur_source(name);
      if (blur_source != INVALID_IMAGE_ID) {
        break;
      }
    }
    if (blur_source != INVALID_IMAGE_ID) {
      this->state_->blur_source = blur_source;
      Format blur_format = graph.image_format(blur_source);
      this->state_->blur_src = graph.add_color_target_scaled(blur_format, 2);
      this->state_->blur_mid_image = graph.add_color_target_scaled(blur_format, 4);
      this->state_->blur_out = graph.add_color_target_scaled(blur_format, 2);
      graph.bind_image("ui.blur.src", this->state_->blur_src);
      graph.bind_image("ui.blur.mid", this->state_->blur_mid_image);
      graph.bind_image("ui.blur.out", this->state_->blur_out);

      const auto make_blur_pass = [&](
                                    std::string name,
                                    ImageId source,
                                    ImageId destination,
                                    uint32_t source_divisor,
                                    uint32_t mode
                                  ) -> hierro::Status {
        auto& blur = graph.add_pass(std::move(name));
        blur.set_phase(render_phases::kUiOverlay);
        blur.read(source);
        blur.write_color(ColorAttachment { destination, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
        HIERRO_RETURN_IF_ERROR(blur.attach_pipeline(
          this->config_.blur_shader_path,
          GraphicsPipelineState { .cull_mode = CullMode::eNone }
        ));
        blur.set_enabled(false);
        blur.on_execute(
          [world_ptr, source, source_divisor, mode](RenderContext& ctx) -> hierro::Status {
            HIERRO_ASSIGN_OR_RETURN(auto sampled, ctx.sampled(source));
            const auto extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
            BlurPush push;
            push.src_tex = sampled.image;
            push.src_samp = sampled.sampler;
            push.texel_size = glm::vec2(
              float(source_divisor) / float(std::max(extent.width, 1u)),
              float(source_divisor) / float(std::max(extent.height, 1u))
            );
            push.mode = mode;
            ctx.push_data(push);
            ctx.draw(3);
            return hierro::Ok();
          }
        );
        return hierro::Ok();
      };

      HIERRO_RETURN_IF_ERROR(make_blur_pass("ui_blur_down", blur_source, this->state_->blur_src, 1, 0));
      HIERRO_RETURN_IF_ERROR(
        make_blur_pass("ui_blur_mid", this->state_->blur_src, this->state_->blur_mid_image, 2, 0)
      );
      HIERRO_RETURN_IF_ERROR(
        make_blur_pass("ui_blur_up", this->state_->blur_mid_image, this->state_->blur_out, 4, 1)
      );
      this->state_->blur_down = graph.find_pass("ui_blur_down");
      this->state_->blur_mid = graph.find_pass("ui_blur_mid");
      this->state_->blur_up = graph.find_pass("ui_blur_up");
    }
    auto& pass = graph.add_pass("ui_overlay");
    pass.set_phase(render_phases::kUiOverlay);
    pass.write_color(ColorAttachment { this->config_.target, LoadOp::eLoad, {} });
    for (const std::string_view dependency_name : {
           "sprite_2d",
           "gizmos_2d",
           "post2d_bloom_y",
           "post2d_composite",
         }) {
      if (auto* dependency = graph.find_pass(dependency_name); dependency) {
        pass.after(*dependency);
      }
    }
    if (this->state_->blur_out != INVALID_IMAGE_ID) {
      pass.read(this->state_->blur_out);
    }
    for (const auto& name : this->config_.extra_read_image_names) {
      const auto image = graph.find_image(name);
      if (
        image && *image != SWAPCHAIN_ID && *image != this->config_.target
        && graph.image_samples(*image) == SampleCount::e1
      ) {
        pass.read(*image);
      }
    }
    // Secondary-camera and other host-provided camera.* images are read by
    // name; no user-side extra_read_image_names bookkeeping is required.
    for (const auto& image : graph.named_images()) {
      if (image.id == SWAPCHAIN_ID || image.id == this->config_.target) {
        continue;
      }
      if (image.name.starts_with("camera.") && graph.image_samples(image.id) == SampleCount::e1) {
        pass.read(image.id);
      }
    }
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eNone,
        .depth_test = false,
        .depth_write = false,
        .blend = BlendMode::eAlpha,
        .samples = graph.image_samples(this->config_.target),
      }
    ));
    HIERRO_ASSIGN_OR_RETURN(
      auto* premultiplied_pipeline,
      pass.create_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eNone,
          .depth_test = false,
          .depth_write = false,
          .blend = BlendMode::ePremultipliedAlpha,
          .samples = graph.image_samples(this->config_.target),
        }
      )
    );
    auto* alpha_pipeline = pass.pipeline;
    pass.on_execute(
      [this, world_ptr, alpha_pipeline, premultiplied_pipeline](
        RenderContext& ctx
      ) -> hierro::Status {
        auto& queue = world_ptr->resource<UiDrawQueue>();
        queue.sort();
        const auto extent = ctx.extent();
        const float screen_width = float(std::max(extent.width, 1u));
        const float screen_height = float(std::max(extent.height, 1u));
        bool premultiplied_bound = false;

        const auto bind_premultiplied = [&](bool premultiplied) -> hierro::Status {
          if (premultiplied == premultiplied_bound) {
            return hierro::Ok();
          }
          HIERRO_RETURN_IF_ERROR(
            ctx.bind_pipeline(premultiplied ? premultiplied_pipeline : alpha_pipeline)
          );
          premultiplied_bound = premultiplied;
          return hierro::Ok();
        };

        const auto draw_blur_region = [&](const UiBlurRegion& region) -> hierro::Status {
          if (
            this->state_->blur_out == INVALID_IMAGE_ID || region.bounds.width == 0
            || region.bounds.height == 0
          ) {
            return hierro::Ok();
          }
          HIERRO_ASSIGN_OR_RETURN(auto sampled, ctx.sampled(this->state_->blur_out));
          HIERRO_RETURN_IF_ERROR(bind_premultiplied(false));
          ctx.set_scissor(0, 0, extent.width, extent.height);
          const float left = float(region.bounds.x);
          const float top = float(region.bounds.y);
          const float right = left + float(region.bounds.width);
          const float bottom = top + float(region.bounds.height);
          const std::array<UiVertex, 4> vertices {
            UiVertex { glm::vec2(left, top),
                       glm::vec2(left / screen_width, top / screen_height),
                       pack_rgba(region.tint_rgba) },
            UiVertex { glm::vec2(right, top),
                       glm::vec2(right / screen_width, top / screen_height),
                       pack_rgba(region.tint_rgba) },
            UiVertex { glm::vec2(right, bottom),
                       glm::vec2(right / screen_width, bottom / screen_height),
                       pack_rgba(region.tint_rgba) },
            UiVertex { glm::vec2(left, bottom),
                       glm::vec2(left / screen_width, bottom / screen_height),
                       pack_rgba(region.tint_rgba) },
          };
          const std::array<uint32_t, 6> indices { 0, 1, 2, 0, 2, 3 };
          HIERRO_ASSIGN_OR_RETURN(
            auto vertex_address,
            ctx.upload_transient(vertices.data(), sizeof(vertices), alignof(UiVertex))
          );
          HIERRO_ASSIGN_OR_RETURN(
            auto index_address,
            ctx.upload_transient(indices.data(), sizeof(indices), alignof(uint32_t))
          );
          UiPush push;
          push.verts = vertex_address;
          push.indices = index_address;
          push.screen_size = glm::vec2(screen_width, screen_height);
          push.texture = sampled.image;
          push.sampler = sampled.sampler;
          push.flags = static_cast<uint32_t>(UiDrawFlags::SdfRoundedRect);
          push.vertex_offset = 0;
          push.rect_bounds =
            glm::vec4(left, top, float(region.bounds.width), float(region.bounds.height));
          push.corner_radii = region.corner_radii;
          push.border_color = glm::vec4(
            float((region.border_rgba >> 24) & 0xffu) / 255.f,
            float((region.border_rgba >> 16) & 0xffu) / 255.f,
            float((region.border_rgba >> 8) & 0xffu) / 255.f,
            float(region.border_rgba & 0xffu) / 255.f
          );
          push.border_width = region.border_width;
          push.shadow_softness = 0.f;
          ctx.push_data(push);
          ctx.draw(6, 1, 0, 0);
          return hierro::Ok();
        };

        struct RenderEvent {
          int32_t z_layer = 0;
          bool blur = false;
          size_t index = 0;
        };
        std::vector<RenderEvent> events;
        events.reserve(queue.batches.size() + queue.blur_regions.size());
        for (size_t i = 0; i < queue.batches.size(); ++i) {
          events.push_back(RenderEvent { queue.batches[i].z_layer, false, i });
        }
        for (size_t i = 0; i < queue.blur_regions.size(); ++i) {
          events.push_back(RenderEvent { queue.blur_regions[i].z_layer, true, i });
        }
        std::stable_sort(
          events.begin(),
          events.end(),
          [](const RenderEvent& a, const RenderEvent& b) {
            if (a.z_layer != b.z_layer) {
              return a.z_layer < b.z_layer;
            }
            return a.blur && !b.blur;
          }
        );

        for (const auto& event : events) {
          if (event.blur) {
            HIERRO_RETURN_IF_ERROR(draw_blur_region(queue.blur_regions[event.index]));
            continue;
          }
          auto& list = queue.batches[event.index].list;
          if (list.vertices.empty() || list.indices.empty()) {
            continue;
          }
          HIERRO_ASSIGN_OR_RETURN(
            auto vertex_address,
            ctx.upload_transient(
              list.vertices.data(),
              list.vertices.size() * sizeof(UiVertex),
              alignof(UiVertex)
            )
          );
          HIERRO_ASSIGN_OR_RETURN(
            auto index_address,
            ctx.upload_transient(
              list.indices.data(),
              list.indices.size() * sizeof(uint32_t),
              alignof(uint32_t)
            )
          );
          for (const auto& command : list.commands) {
            if (command.index_count == 0) {
              continue;
            }
            const bool premultiplied =
              (command.flags & static_cast<uint32_t>(UiDrawFlags::PremultipliedAlpha)) != 0u;
            HIERRO_RETURN_IF_ERROR(bind_premultiplied(premultiplied));
            SampledImage command_texture = command.texture;
            if (command.graph_image != INVALID_IMAGE_ID) {
              HIERRO_ASSIGN_OR_RETURN(command_texture, ctx.sampled(command.graph_image));
            }
            if (command.scissor.width == 0 || command.scissor.height == 0) {
              ctx.set_scissor(0, 0, extent.width, extent.height);
            } else {
              ctx.set_scissor(
                command.scissor.x,
                command.scissor.y,
                command.scissor.width,
                command.scissor.height
              );
            }
            ctx.push_data(
              UiPush {
                vertex_address,
                index_address,
                glm::vec2(screen_width, screen_height),
                command_texture.image,
                command_texture.sampler,
                command.flags,
                command.vertex_offset,
                command.rect_bounds,
                command.corner_radii,
                command.border_color,
                command.border_width,
                command.shadow_softness,
              }
            );
            ctx.draw(command.index_count, 1, command.index_offset, 0);
          }
        }
        return hierro::Ok();
      }
    );
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
