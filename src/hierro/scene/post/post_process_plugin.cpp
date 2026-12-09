#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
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

  const Bloom* active_bloom(World& world) {
    const auto camera = scene_internal::find_primary_camera_entity(world);
    return camera != entt::null ? world.registry().try_get<Bloom>(camera) : nullptr;
  }

  const PostProcess* active_post_process(World& world) {
    const auto camera = scene_internal::find_primary_camera_entity(world);
    return camera != entt::null ? world.registry().try_get<PostProcess>(camera) : nullptr;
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
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Post-Processing",
      160,
      false,
      [](World& w, DebugUi& ui) {
        const auto camera = scene_internal::find_primary_camera_entity(w);
        if (camera == entt::null) {
          ui.text_muted("No active primary camera.");
          return;
        }
        auto* bloom = w.registry().try_get<Bloom>(camera);
        bool bloom_enabled = bloom && bloom->enabled;
        if (ui.checkbox("Bloom enabled", bloom_enabled)) {
          if (!bloom && bloom_enabled) {
            bloom = &w.registry().emplace<Bloom>(camera);
          }
          if (bloom) {
            bloom->enabled = bloom_enabled;
          }
        }
        if (bloom) {
          ui.slider_float("Bloom threshold", bloom->threshold, 0.f, 4.f);
          ui.slider_float("Bloom intensity", bloom->intensity, 0.f, 1.f);
        }
        auto* post = w.registry().try_get<PostProcess>(camera);
        bool post_enabled = post && post->enabled;
        if (ui.checkbox("Post-process enabled", post_enabled)) {
          if (!post && post_enabled) {
            post = &w.registry().emplace<PostProcess>(camera);
          }
          if (post) {
            post->enabled = post_enabled;
          }
        }
        if (!post) {
          ui.text_muted("PostProcess is not attached to the primary camera.");
          return;
        }
        ui.slider_float("Exposure", post->exposure, 0.1f, 4.f);
        ui.slider_float("Radial blur", post->radial_blur_strength, 0.f, 1.f);
        ui.slider_float("Radial blur center X", post->radial_blur_center.x, 0.f, 1.f);
        ui.slider_float("Radial blur center Y", post->radial_blur_center.y, 0.f, 1.f);
        ui.slider_float("Vignette", post->vignette_strength, 0.f, 1.f);
        ui.slider_float("Vignette softness", post->vignette_softness, 0.f, 1.f);
        ui.slider_float("Vignette red", post->vignette_color.r, 0.f, 1.f);
        ui.slider_float("Vignette green", post->vignette_color.g, 0.f, 1.f);
        ui.slider_float("Vignette blue", post->vignette_color.b, 0.f, 1.f);
      }
    );
  });
  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        const auto* bloom = active_bloom(world);
        const bool bloom_enabled = bloom && bloom->enabled;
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
        return hierro::Ok();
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
        pass.set_phase(render_phases::kPostProcess);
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
            const auto* settings = active_bloom(*world_ptr);
            if (!settings || !settings->enabled) {
              return hierro::Ok();
            }
            ImageId source_id = src;
            if (scene_input) {
              const auto current =
                world_ptr->resource<RenderDevice>().graph().find_image(input_name);
              if (!current) {
                return hierro::NotFound("post_process: missing " + input_name);
              }
              source_id = *current;
            }
            HIERRO_ASSIGN_OR_RETURN(auto source, ctx.sampled(source_id));
            SampledImage secondary {};
            if (aux != INVALID_IMAGE_ID) {
              HIERRO_ASSIGN_OR_RETURN(secondary, ctx.sampled(aux));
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
            push.threshold = settings->threshold;
            push.soft_knee = 0.5f;
            push_bloom(ctx, push);
            ctx.draw(3);
            return hierro::Ok();
          }
        );
        return hierro::Ok();
      };

      HIERRO_RETURN_IF_ERROR(
        add_bloom_pass("bloom_prefilter", *input_color, INVALID_IMAGE_ID, down[0], 0, true)
      );
      for (uint32_t i = 1; i < down.size(); ++i) {
        HIERRO_RETURN_IF_ERROR(add_bloom_pass(
          "bloom_down_" + std::to_string(i),
          down[i - 1],
          INVALID_IMAGE_ID,
          down[i],
          1
        ));
      }
      for (int i = 2; i >= 0; --i) {
        const ImageId src = i == 2 ? down[3] : up[static_cast<size_t>(i + 1)];
        HIERRO_RETURN_IF_ERROR(add_bloom_pass(
          "bloom_up_" + std::to_string(i),
          src,
          down[static_cast<size_t>(i)],
          up[static_cast<size_t>(i)],
          2
        ));
      }
    }

    auto& tonemap = graph.add_pass("post_tonemap");
    tonemap.set_phase(render_phases::kPostProcess);
    tonemap.set_dynamic_read(*input_color);
    if (has_bloom) {
      tonemap.read(up[0]);
    }
    tonemap.write_color(
      ColorAttachment { this->config_.output_target, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
    );
    HIERRO_RETURN_IF_ERROR(tonemap.attach_pipeline(
      this->config_.tonemap_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    graph.bind_image(this->config_.output_color_name, this->config_.output_target);
    tonemap.on_execute(
      [this, has_bloom, bloom_texture = has_bloom ? up[0] : INVALID_IMAGE_ID, world_ptr](
        RenderContext& ctx
      ) -> hierro::Status {
        const auto* bloom_settings = active_bloom(*world_ptr);
        const auto* post_settings = active_post_process(*world_ptr);
        const auto current =
          world_ptr->resource<RenderDevice>().graph().find_image(this->config_.input_color_name);
        if (!current) {
          return hierro::NotFound("post_process: missing " + this->config_.input_color_name);
        }
        HIERRO_ASSIGN_OR_RETURN(auto scene, ctx.sampled(*current));
        SampledImage bloom {};
        if (has_bloom) {
          HIERRO_ASSIGN_OR_RETURN(bloom, ctx.sampled(bloom_texture));
        }
        TonemapPush push;
        push.scene_tex = scene.image;
        push.scene_samp = scene.sampler;
        push.bloom_tex = bloom.image;
        push.bloom_samp = bloom.sampler;
        const bool post_enabled = post_settings && post_settings->enabled;
        const bool bloom_enabled = bloom_settings && bloom_settings->enabled;
        push.exposure = post_enabled ? post_settings->exposure : 1.f;
        push.bloom_intensity = bloom_enabled ? bloom_settings->intensity : 0.f;
        push.has_bloom = has_bloom && bloom_enabled ? 1.f : 0.f;
        push.radial_blur_strength = post_enabled ? post_settings->radial_blur_strength : 0.f;
        push.radial_center_x = post_enabled ? post_settings->radial_blur_center.x : 0.5f;
        push.radial_center_y = post_enabled ? post_settings->radial_blur_center.y : 0.5f;
        push.vignette_strength = post_enabled ? post_settings->vignette_strength : 0.f;
        push.vignette_softness = post_enabled ? post_settings->vignette_softness : 0.45f;
        push.vignette_r = post_enabled ? post_settings->vignette_color.r : 0.f;
        push.vignette_g = post_enabled ? post_settings->vignette_color.g : 0.f;
        push.vignette_b = post_enabled ? post_settings->vignette_color.b : 0.f;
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
