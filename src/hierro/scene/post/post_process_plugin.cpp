#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  struct BloomPush {
    uint32_t src_tex = UINT32_MAX;
    uint32_t src_samp = UINT32_MAX;
    uint32_t aux_tex = UINT32_MAX;
    uint32_t aux_samp = UINT32_MAX;
    uint32_t mode = 0;
    float inv_width = 0.f;
    float inv_height = 0.f;
    float threshold = 1.f;
    float soft_knee = 0.5f;
    float pad0 = 0.f;
    float pad1 = 0.f;
    float pad2 = 0.f;
  };

  static_assert(sizeof(BloomPush) == 48);

  struct TonemapPush {
    uint32_t scene_tex = UINT32_MAX;
    uint32_t scene_samp = UINT32_MAX;
    uint32_t bloom_tex = UINT32_MAX;
    uint32_t bloom_samp = UINT32_MAX;
    float exposure = 1.f;
    float bloom_intensity = 0.12f;
    float has_bloom = 0.f;
    float radial_blur_strength = 0.f;
    float radial_center_x = 0.5f;
    float radial_center_y = 0.5f;
    float vignette_strength = 0.f;
    float vignette_softness = 0.45f;
    float vignette_r = 0.f;
    float vignette_g = 0.f;
    float vignette_b = 0.f;
    float pad0 = 0.f;
  };

  static_assert(sizeof(TonemapPush) == 64);

  void push_bloom(RenderContext& ctx, const BloomPush& push) {
    ctx.push_data(push);
  }
} // namespace

PostProcessPlugin::PostProcessPlugin(PostProcessConfig config) : config_(std::move(config)) {}

std::string_view PostProcessPlugin::name() const {
  return "post_process";
}

std::optional<std::string_view> PostProcessPlugin::slot() const {
  return "post_process";
}

std::vector<PluginId> PostProcessPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> PostProcessPlugin::after_slots() const {
  return { "main_renderer",        "skybox",       "ssr", "ssgi", "anti_aliasing",
           "transparent_renderer", "scene_effects" };
}

hierro::Status PostProcessPlugin::build(App& app) {
  app.world().ensure_resource<PostProcessSettings>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Post-Processing",
      160,
      false,
      [](World& w, DebugUi& ui) {
        auto* settings = w.try_resource<PostProcessSettings>();
        if (!settings) {
          return;
        }
        std::array<std::string_view, 3> presets { "Off", "Neutral", "Cinematic" };
        int preset = static_cast<int>(settings->preset);
        if (ui.combo("Preset", preset, presets)) {
          apply_preset(*settings, static_cast<PostProcessPreset>(preset));
        }
        ui.checkbox("Enabled", settings->enabled);
        ui.slider_float("Exposure", settings->exposure, 0.1f, 4.f);
        bool bloom = settings->bloom_enabled && settings->enable_bloom;
        if (ui.checkbox("Bloom enabled", bloom)) {
          settings->bloom_enabled = bloom;
          settings->enable_bloom = bloom;
        }
        ui.slider_float("Bloom threshold", settings->bloom_threshold, 0.f, 4.f);
        ui.slider_float("Bloom intensity", settings->bloom_intensity, 0.f, 1.f);
        ui.slider_float("Radial blur", settings->radial_blur_strength, 0.f, 1.f);
        ui.slider_float("Radial blur center X", settings->radial_blur_center.x, 0.f, 1.f);
        ui.slider_float("Radial blur center Y", settings->radial_blur_center.y, 0.f, 1.f);
        ui.slider_float("Vignette", settings->vignette_strength, 0.f, 1.f);
        ui.slider_float("Vignette softness", settings->vignette_softness, 0.f, 1.f);
        ui.slider_float("Vignette red", settings->vignette_color.r, 0.f, 1.f);
        ui.slider_float("Vignette green", settings->vignette_color.g, 0.f, 1.f);
        ui.slider_float("Vignette blue", settings->vignette_color.b, 0.f, 1.f);
      }
    );
  });
  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status {
        auto* camera = world.try_resource<FrameCamera>();
        if (!camera || camera->entity == entt::null) {
          return hierro::Ok();
        }
        const auto key = static_cast<uint32_t>(entt::to_integral(camera->entity));
        auto* bloom = world.registry().try_get<Bloom>(camera->entity);
        auto& settings = world.resource<PostProcessSettings>();
        if (!bloom) {
          this->synced_bloom_.erase(key);
          settings.bloom_enabled = false;
          settings.enable_bloom = false;
          return hierro::Ok();
        }
        const auto found = this->synced_bloom_.find(key);
        if (found == this->synced_bloom_.end()) {
          settings.bloom_enabled = bloom->enabled;
          settings.enable_bloom = bloom->enabled;
          settings.bloom_intensity = bloom->intensity;
          settings.bloom_threshold = bloom->threshold;
        } else if (!(found->second == *bloom)) {
          if (found->second.enabled != bloom->enabled) {
            settings.bloom_enabled = bloom->enabled;
            settings.enable_bloom = bloom->enabled;
          }
          if (found->second.intensity != bloom->intensity) {
            settings.bloom_intensity = bloom->intensity;
          }
          if (found->second.threshold != bloom->threshold) {
            settings.bloom_threshold = bloom->threshold;
          }
        }
        this->synced_bloom_.insert_or_assign(key, *bloom);
        return hierro::Ok();
      }
    )
    .after<ExtractCoreSet>();
  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) {
        const auto* settings = world.try_resource<PostProcessSettings>();
        auto* render = world.try_resource<RenderDevice>();
        if (!settings || !render) {
          return;
        }
        const bool bloom_enabled =
          settings->enabled && settings->bloom_enabled && settings->enable_bloom;
        auto& graph = render->graph();
        for (const std::string_view name : { "bloom_prefilter",
                                             "bloom_down_1",
                                             "bloom_down_2",
                                             "bloom_down_3",
                                             "bloom_up_0",
                                             "bloom_up_1",
                                             "bloom_up_2" }) {
          if (auto* pass = graph.find_pass(name); pass) {
            pass->set_enabled(bloom_enabled);
          }
        }
        if (const auto current = graph.find_image(this->config_.input_color_name); current) {
          for (const std::string_view name : { "bloom_prefilter", "post_tonemap" }) {
            if (auto* pass = graph.find_pass(name); pass) {
              pass->set_dynamic_read(*current);
            }
          }
        }
      }
    )
    .after<ExtractCoreSet>();
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    const auto input_color = graph.find_image(this->config_.input_color_name);
    if (!input_color || *input_color == this->config_.output_target) {
      graph.add_diagnostic(
        !input_color ? "post_process skipped: missing " + this->config_.input_color_name
                     : "post_process skipped: input and output targets are the same"
      );
      return hierro::Ok();
    }
    if (this->config_.output_target != SWAPCHAIN_ID) {
      graph.export_image(this->config_.output_target);
    }
    auto* world_ptr = &world;

    std::array<ImageId, 4> down {};
    std::array<ImageId, 3> up {};
    bool has_bloom = this->config_.enable_bloom;
    if (has_bloom) {
      for (uint32_t i = 0; i < down.size(); ++i) {
        down[i] = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2u << i);
      }
      for (uint32_t i = 0; i < up.size(); ++i) {
        up[i] = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2u << i);
      }

      const auto add_bloom_pass = [&](
                                    std::string name,
                                    ImageId src,
                                    ImageId aux,
                                    ImageId dst,
                                    uint32_t mode,
                                    bool scene_input = false
                                  ) {
        auto& pass = graph.add_pass(name);
        if (scene_input) {
          pass.set_dynamic_read(src);
        } else {
          pass.read(src);
        }
        if (aux != INVALID_IMAGE_ID) {
          pass.read(aux);
        }
        pass.write_color(ColorAttachment { dst, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
        auto status = pass.attach_pipeline(
          this->config_.bloom_shader_path,
          GraphicsPipelineState { .cull_mode = CullMode::eNone }
        );
        if (!status) {
          return status;
        }
        pass.on_execute(
          [src, aux, mode, scene_input, input_name = this->config_.input_color_name, world_ptr](
            RenderContext& ctx
          ) -> hierro::Status {
            const auto& settings = world_ptr->resource<PostProcessSettings>();
            ImageId source_id = src;
            if (scene_input) {
              const auto current =
                world_ptr->resource<RenderDevice>().graph().find_image(input_name);
              if (!current) {
                return hierro::NotFound("post_process: missing " + input_name);
              }
              source_id = *current;
            }
            ASSIGN_OR_RETURN(auto source, ctx.sampled(source_id));
            SampledImage secondary {};
            if (aux != INVALID_IMAGE_ID) {
              ASSIGN_OR_RETURN(secondary, ctx.sampled(aux));
            }
            const auto extent = ctx.extent();
            BloomPush push;
            push.src_tex = source.image;
            push.src_samp = source.sampler;
            push.aux_tex = secondary.image;
            push.aux_samp = secondary.sampler;
            push.mode = mode;
            push.inv_width = 1.f / float(std::max(1u, extent.width));
            push.inv_height = 1.f / float(std::max(1u, extent.height));
            push.threshold = settings.bloom_threshold;
            push.soft_knee = settings.bloom_soft_knee;
            push_bloom(ctx, push);
            ctx.draw(3);
            return hierro::Ok();
          }
        );
        return hierro::Ok();
      };

      RETURN_IF_ERROR(
        add_bloom_pass("bloom_prefilter", *input_color, INVALID_IMAGE_ID, down[0], 0, true)
      );
      for (uint32_t i = 1; i < down.size(); ++i) {
        RETURN_IF_ERROR(add_bloom_pass(
          "bloom_down_" + std::to_string(i),
          down[i - 1],
          INVALID_IMAGE_ID,
          down[i],
          1
        ));
      }
      for (int i = 2; i >= 0; --i) {
        const ImageId src = i == 2 ? down[3] : up[static_cast<size_t>(i + 1)];
        RETURN_IF_ERROR(add_bloom_pass(
          "bloom_up_" + std::to_string(i),
          src,
          down[static_cast<size_t>(i)],
          up[static_cast<size_t>(i)],
          2
        ));
      }
    }

    auto& tonemap = graph.add_pass("post_tonemap");
    tonemap.set_dynamic_read(*input_color);
    if (has_bloom) {
      tonemap.read(up[0]);
    }
    tonemap.write_color(
      ColorAttachment { this->config_.output_target, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
    );
    RETURN_IF_ERROR(tonemap.attach_pipeline(
      this->config_.tonemap_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    graph.bind_image(this->config_.output_color_name, this->config_.output_target);
    tonemap.on_execute(
      [this, has_bloom, bloom_texture = has_bloom ? up[0] : INVALID_IMAGE_ID, world_ptr](
        RenderContext& ctx
      ) -> hierro::Status {
        const auto& settings = world_ptr->resource<PostProcessSettings>();
        const auto current =
          world_ptr->resource<RenderDevice>().graph().find_image(this->config_.input_color_name);
        if (!current) {
          return hierro::NotFound("post_process: missing " + this->config_.input_color_name);
        }
        ASSIGN_OR_RETURN(auto scene, ctx.sampled(*current));
        SampledImage bloom {};
        if (has_bloom) {
          ASSIGN_OR_RETURN(bloom, ctx.sampled(bloom_texture));
        }
        TonemapPush push;
        push.scene_tex = scene.image;
        push.scene_samp = scene.sampler;
        push.bloom_tex = bloom.image;
        push.bloom_samp = bloom.sampler;
        push.exposure = settings.enabled ? settings.exposure : 1.f;
        push.bloom_intensity = settings.bloom_intensity;
        push.has_bloom =
          has_bloom && settings.enabled && settings.bloom_enabled && settings.enable_bloom ? 1.f
                                                                                           : 0.f;
        push.radial_blur_strength = settings.enabled ? settings.radial_blur_strength : 0.f;
        push.radial_center_x = settings.radial_blur_center.x;
        push.radial_center_y = settings.radial_blur_center.y;
        push.vignette_strength = settings.enabled ? settings.vignette_strength : 0.f;
        push.vignette_softness = settings.vignette_softness;
        push.vignette_r = settings.vignette_color.r;
        push.vignette_g = settings.vignette_color.g;
        push.vignette_b = settings.vignette_color.b;
        ctx.push_data(push);
        ctx.draw(3);
        return hierro::Ok();
      }
    );
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
