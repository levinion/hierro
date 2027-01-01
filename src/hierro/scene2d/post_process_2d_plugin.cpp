#include "hierro/scene2d/post_process_2d_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/scene2d/gizmos_2d_plugin.hpp"
#include "hierro/scene2d/sprite_2d_plugin.hpp"
#include <algorithm>
#include <string>
#include <utility>
#include "hierro/scene2d/render_targets_2d.hpp"

namespace hierro {
namespace {
  struct Post2dPush {
    uint32_t src_tex = UINT32_MAX;
    uint32_t src_samp = UINT32_MAX;
    uint32_t bloom_tex = UINT32_MAX;
    uint32_t bloom_samp = UINT32_MAX;
    uint32_t mode = 3;
    uint32_t enabled = 1;
    uint32_t bloom_enabled = 1;
    uint32_t pad0 = 0;
    float inv_width = 0.f;
    float inv_height = 0.f;
    float threshold = 1.f;
    float intensity = 0.25f;
    float exposure = 1.f;
    float pad1 = 0.f;
  };

  static_assert(sizeof(Post2dPush) == 56);

  entt::entity active_camera_2d(World& world) {
    auto view = world.registry().view<const Camera2d>();
    for (const auto entity : view) {
      if (view.get<Camera2d>(entity).active) {
        return entity;
      }
    }
    return entt::null;
  }

  PostProcess2d* active_post_process(World& world) {
    const auto entity = active_camera_2d(world);
    return entity != entt::null ? world.registry().try_get<PostProcess2d>(entity) : nullptr;
  }

  void draw_post_process_2d_debug_panel(World& world, DebugUi& ui) {
    auto* settings = active_post_process(world);
    if (!settings) {
      ui.text_muted("Attach PostProcess2d to the active Camera2d.");
      return;
    }
    ui.checkbox("Enabled", settings->enabled);
    ui.checkbox("Bloom", settings->enable_bloom);
    ui.slider_float("Exposure", settings->exposure, 0.1f, 4.f);
    ui.slider_float("Bloom threshold", settings->bloom_threshold, 0.f, 4.f);
    ui.slider_float("Bloom intensity", settings->bloom_intensity, 0.f, 1.f);
  }

  void register_post_process_2d_debug_panel(World& world) {
    register_debug_panel_if_present(
      world,
      "2D Post-Processing",
      216,
      false,
      [](World& world, DebugUi& ui) { draw_post_process_2d_debug_panel(world, ui); }
    );
  }

  void sync_post_process_2d_passes(World& world) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return;
    }
    const auto* settings = active_post_process(world);
    const bool enabled = settings && settings->enabled;
    const bool bloom = enabled && settings->enable_bloom;
    auto& graph = render->graph();
    const auto& targets = world.ensure_resource<Scene2dTargets>();
    for (const auto id : targets.bloom_passes) {
      if (auto* pass = graph.pass(id); pass) {
        pass->set_enabled(bloom);
      }
    }
    if (auto* composite = graph.pass(targets.post_composite_pass); composite) {
      composite->set_enabled(enabled);
    }
  }

  hierro::Status add_post_process_2d_bloom_pass(
    World& world,
    RenderGraph& graph,
    Scene2dTargets& targets,
    const PostProcess2dConfig& config,
    std::string name,
    ImageId source,
    ImageId destination,
    uint32_t mode,
    uint32_t divisor
  ) {
    auto* world_ptr = &world;
    auto& pass = graph.add_pass(name);
    targets.bloom_passes.push_back(pass.id());
    if (name == "post2d_bloom_prefilter") {
      targets.bloom_prefilter_pass = pass.id();
    }
    pass.read(source);
    pass.write_color(ColorAttachment { destination, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
      config.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    pass.on_execute([world_ptr, source, mode, divisor](RenderContext& ctx) -> hierro::Status {
      const auto* settings = active_post_process(*world_ptr);
      auto* render = world_ptr->try_resource<RenderDevice>();
      if (!settings || !render) {
        return hierro::Ok();
      }
      HIERRO_ASSIGN_OR_RETURN(auto sampled, ctx.sampled(source));
      const auto extent = render->get_renderer().get_extent();
      Post2dPush push;
      push.src_tex = sampled.image;
      push.src_samp = sampled.sampler;
      push.mode = mode;
      push.threshold = settings->bloom_threshold;
      push.inv_width = 1.f / float(std::max(1u, extent.width / divisor));
      push.inv_height = 1.f / float(std::max(1u, extent.height / divisor));
      ctx.push_data(push);
      ctx.draw(3);
      return hierro::Ok();
    });
    pass.set_enabled(false);
    return hierro::Ok();
  }

  hierro::Status setup_post_process_2d(World& world, const PostProcess2dConfig& config) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<Scene2dTargets>();
    const auto hdr = targets.hdr_color;
    if (hdr == ImageId {}) {
      graph.add_diagnostic("post_process_2d skipped: missing scene2d color target");
      return hierro::Ok();
    }
    if (config.target != ImageId::swapchain() && hdr == config.target) {
      graph.add_diagnostic("post_process_2d skipped: input and output targets are the same");
      return hierro::Ok();
    }
    if (config.target != ImageId::swapchain()) {
      graph.export_image(config.target);
    }
    targets.final_color = config.target;
    targets.bloom_passes.clear();
    auto& outputs = world.ensure_resource<RenderOutputs>();
    outputs.scene_color = config.target != ImageId::swapchain() ? config.target : targets.hdr_color;

    const auto bloom_a = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);
    const auto bloom_b = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);
    const auto bloom_c = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);

    HIERRO_RETURN_IF_ERROR(add_post_process_2d_bloom_pass(
      world,
      graph,
      targets,
      config,
      "post2d_bloom_prefilter",
      hdr,
      bloom_a,
      0,
      1
    ));
    HIERRO_RETURN_IF_ERROR(add_post_process_2d_bloom_pass(
      world,
      graph,
      targets,
      config,
      "post2d_bloom_x",
      bloom_a,
      bloom_b,
      1,
      2
    ));
    HIERRO_RETURN_IF_ERROR(add_post_process_2d_bloom_pass(
      world,
      graph,
      targets,
      config,
      "post2d_bloom_y",
      bloom_b,
      bloom_c,
      2,
      2
    ));

    auto& composite = graph.add_pass("post2d_composite");
    targets.post_composite_pass = composite.id();
    composite.read(hdr);
    composite.read(bloom_c);
    if (config.target == ImageId::swapchain()) {
      composite.write_color(
        ColorAttachment { ImageId::swapchain(), LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
      );
    } else {
      composite.write_color(
        ColorAttachment { config.target, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
      );
    }
    HIERRO_RETURN_IF_ERROR(composite.attach_pipeline(
      config.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    const auto wire_hdr_writers = [&](Pass& dependent) {
      for (const auto id : targets.hdr_writers) {
        if (auto* writer = graph.pass(id); writer) {
          dependent.after(*writer);
        }
      }
    };
    if (auto* prefilter = graph.pass(targets.bloom_prefilter_pass); prefilter) {
      wire_hdr_writers(*prefilter);
    }
    wire_hdr_writers(composite);

    composite.set_enabled(false);
    auto* world_ptr = &world;
    composite.on_execute([world_ptr, hdr, bloom = bloom_c](RenderContext& ctx) -> hierro::Status {
      const auto* settings = active_post_process(*world_ptr);
      if (!settings) {
        return hierro::Ok();
      }
      HIERRO_ASSIGN_OR_RETURN(auto scene, ctx.sampled(hdr));
      HIERRO_ASSIGN_OR_RETURN(auto bloom_image, ctx.sampled(bloom));
      Post2dPush push;
      push.src_tex = scene.image;
      push.src_samp = scene.sampler;
      push.bloom_tex = bloom_image.image;
      push.bloom_samp = bloom_image.sampler;
      push.mode = 3;
      push.enabled = settings->enabled ? 1u : 0u;
      push.bloom_enabled = settings->enabled && settings->enable_bloom ? 1u : 0u;
      push.threshold = settings->bloom_threshold;
      push.intensity = settings->bloom_intensity;
      push.exposure = settings->exposure;
      ctx.push_data(push);
      ctx.draw(3);
      return hierro::Ok();
    });
    return hierro::Ok();
  }
} // namespace

PostProcess2dPlugin::PostProcess2dPlugin(PostProcess2dConfig config) : config_(std::move(config)) {}

std::string_view PostProcess2dPlugin::name() const {
  return "post_process_2d";
}

std::vector<PluginId> PostProcess2dPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<Sprite2dPlugin>() };
}

std::vector<PluginId> PostProcess2dPlugin::after_plugins() const {
  return { plugin_id<Sprite2dPlugin>(), plugin_id<Gizmos2dPlugin>() };
}

hierro::Status PostProcess2dPlugin::build(App& app) {
  app.add_system(Stage::Startup, [](World& world) { register_post_process_2d_debug_panel(world); });
  app.add_system(Stage::RenderExtract, [](World& world) { sync_post_process_2d_passes(world); });
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    return setup_post_process_2d(world, this->config_);
  });
  return hierro::Ok();
}

} // namespace hierro
