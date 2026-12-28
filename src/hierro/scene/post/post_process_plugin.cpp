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

std::vector<PluginId> PostProcessPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

namespace {

struct BloomPassDesc {
  std::string name;
  ImageId src;
  ImageId aux;
  ImageId dst;
  uint32_t mode = 0;
  bool scene_input = false;
};

void draw_post_process_debug_panel(World& world, DebugUi& ui) {
  const auto camera = scene_internal::find_primary_camera_entity(world);
  if (camera == entt::null) {
    ui.text_muted("No active primary camera.");
    return;
  }
  auto* bloom = world.registry().try_get<Bloom>(camera);
  bool bloom_enabled = bloom && bloom->enabled;
  if (ui.checkbox("Bloom enabled", bloom_enabled)) {
    if (!bloom && bloom_enabled) {
      bloom = &world.registry().emplace<Bloom>(camera);
    }
    if (bloom) {
      bloom->enabled = bloom_enabled;
    }
  }
  if (bloom) {
    ui.slider_float("Bloom threshold", bloom->threshold, 0.f, 4.f);
    ui.slider_float("Bloom intensity", bloom->intensity, 0.f, 1.f);
  }
  auto* post = world.registry().try_get<PostProcess>(camera);
  bool post_enabled = post && post->enabled;
  if (ui.checkbox("Post-process enabled", post_enabled)) {
    if (!post && post_enabled) {
      post = &world.registry().emplace<PostProcess>(camera);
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

hierro::Status sync_post_process_passes(
  World& world,
  const std::vector<PassId>& bloom_passes,
  PassId prefilter_pass,
  PassId tonemap_pass
) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::Ok();
  }
  const auto* bloom = active_bloom(world);
  const bool bloom_enabled = bloom && bloom->enabled;
  auto& graph = render->graph();
  for (const auto id : bloom_passes) {
    if (auto* pass = graph.pass(id); pass) {
      pass->set_enabled(bloom_enabled);
    }
  }
  const auto& targets = world.ensure_resource<SceneTargets>();
  if (targets.hdr_color != ImageId{}) {
    if (auto* pass = graph.pass(prefilter_pass); pass) {
      pass->set_dynamic_read(targets.hdr_color);
    }
    if (auto* pass = graph.pass(tonemap_pass); pass) {
      pass->set_dynamic_read(targets.hdr_color);
    }
  }
  return hierro::Ok();
}

hierro::Status execute_bloom_pass(
  World& world,
  RenderContext& ctx,
  ImageId src,
  ImageId aux,
  uint32_t mode,
  bool scene_input
) {
  const auto* settings = active_bloom(world);
  if (!settings || !settings->enabled) {
    return hierro::Ok();
  }
  ImageId source_id = src;
  if (scene_input) {
    source_id = world.ensure_resource<SceneTargets>().hdr_color;
    if (source_id == ImageId{}) {
      return hierro::NotFound("post_process: missing scene color target");
    }
  }
  HIERRO_ASSIGN_OR_RETURN(auto source, ctx.sampled(source_id));
  SampledImage secondary {};
  if (aux != ImageId{}) {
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

hierro::Status add_bloom_pass(
  RenderGraph& graph,
  World& world,
  const PostProcessConfig& config,
  std::vector<PassId>& bloom_passes,
  PassId& prefilter_pass,
  const BloomPassDesc& desc
) {
  auto& pass = graph.add_pass(desc.name);
  pass.set_phase(render_phases::kPostProcess);
  bloom_passes.push_back(pass.id());
  if (desc.name == "bloom_prefilter") {
    prefilter_pass = pass.id();
  }
  if (desc.scene_input) {
    pass.set_dynamic_read(desc.src);
  } else {
    pass.read(desc.src);
  }
  if (desc.aux != ImageId{}) {
    pass.read(desc.aux);
  }
  pass.write_color(ColorAttachment { desc.dst, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
  HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
    config.bloom_shader_path,
    GraphicsPipelineState { .cull_mode = CullMode::eNone }
  ));
  World* world_ptr = &world;
  const ImageId src = desc.src;
  const ImageId aux = desc.aux;
  const uint32_t mode = desc.mode;
  const bool scene_input = desc.scene_input;
  pass.on_execute(
    [world_ptr, src, aux, mode, scene_input](RenderContext& ctx) -> hierro::Status {
      return execute_bloom_pass(*world_ptr, ctx, src, aux, mode, scene_input);
    }
  );
  return hierro::Ok();
}

hierro::StatusOr<ImageId> build_bloom_chain(
  RenderGraph& graph,
  World& world,
  const PostProcessConfig& config,
  ImageId input_color,
  std::vector<PassId>& bloom_passes,
  PassId& prefilter_pass
) {
  std::array<ImageId, 4> down {};
  std::array<ImageId, 3> up {};
  for (uint32_t i = 0; i < down.size(); ++i) {
    down[i] = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2u << i);
  }
  for (uint32_t i = 0; i < up.size(); ++i) {
    up[i] = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2u << i);
  }

  HIERRO_RETURN_IF_ERROR(add_bloom_pass(
    graph,
    world,
    config,
    bloom_passes,
    prefilter_pass,
    BloomPassDesc { "bloom_prefilter", input_color, ImageId{}, down[0], 0, true }
  ));
  for (uint32_t i = 1; i < down.size(); ++i) {
    HIERRO_RETURN_IF_ERROR(add_bloom_pass(
      graph,
      world,
      config,
      bloom_passes,
      prefilter_pass,
      BloomPassDesc {
        "bloom_down_" + std::to_string(i),
        down[i - 1],
        ImageId{},
        down[i],
        1,
        false,
      }
    ));
  }
  for (int i = 2; i >= 0; --i) {
    const ImageId src = i == 2 ? down[3] : up[static_cast<size_t>(i + 1)];
    HIERRO_RETURN_IF_ERROR(add_bloom_pass(
      graph,
      world,
      config,
      bloom_passes,
      prefilter_pass,
      BloomPassDesc {
        "bloom_up_" + std::to_string(i),
        src,
        down[static_cast<size_t>(i)],
        up[static_cast<size_t>(i)],
        2,
        false,
      }
    ));
  }
  return up[0];
}

hierro::Status execute_tonemap_pass(
  World& world,
  RenderContext& ctx,
  bool has_bloom,
  ImageId bloom_texture
) {
  const auto* bloom_settings = active_bloom(world);
  const auto* post_settings = active_post_process(world);
  const auto current = world.ensure_resource<SceneTargets>().hdr_color;
  if (current == ImageId{}) {
    return hierro::NotFound("post_process: missing scene color target");
  }
  HIERRO_ASSIGN_OR_RETURN(auto scene, ctx.sampled(current));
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

hierro::Status setup_post_process_passes(
  World& world,
  const PostProcessConfig& config,
  std::vector<PassId>& bloom_passes,
  PassId& prefilter_pass,
  PassId& tonemap_pass
) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::Ok();
  }
  auto& graph = render->graph();
  auto& targets = world.ensure_resource<SceneTargets>();
  const auto input_color = targets.hdr_color;
  if (input_color == ImageId{} || input_color == config.output_target) {
    graph.add_diagnostic(
      input_color == ImageId{}
        ? "post_process skipped: missing scene color target"
        : "post_process skipped: input and output targets are the same"
    );
    return hierro::Ok();
  }
  if (config.output_target != ImageId::swapchain()) {
    graph.export_image(config.output_target);
  }
  targets.final_color = config.output_target;
  auto& outputs = world.ensure_resource<RenderOutputs>();
  outputs.scene_color = config.output_target != ImageId::swapchain()
    ? config.output_target
    : targets.hdr_color;
  bloom_passes.clear();

  ImageId bloom_texture {};
  const bool has_bloom = config.enable_bloom;
  if (has_bloom) {
    HIERRO_ASSIGN_OR_RETURN(
      bloom_texture,
      build_bloom_chain(
        graph,
        world,
        config,
        input_color,
        bloom_passes,
        prefilter_pass
      )
    );
  }

  auto& tonemap = graph.add_pass("post_tonemap");
  tonemap.set_phase(render_phases::kPostProcess);
  tonemap_pass = tonemap.id();
  tonemap.set_dynamic_read(input_color);
  if (has_bloom) {
    tonemap.read(bloom_texture);
  }
  tonemap.write_color(
    ColorAttachment { config.output_target, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
  );
  HIERRO_RETURN_IF_ERROR(tonemap.attach_pipeline(
    config.tonemap_shader_path,
    GraphicsPipelineState { .cull_mode = CullMode::eNone }
  ));
  World* world_ptr = &world;
  tonemap.on_execute(
    [has_bloom, bloom_texture, world_ptr](RenderContext& ctx) -> hierro::Status {
      return execute_tonemap_pass(*world_ptr, ctx, has_bloom, bloom_texture);
    }
  );
  return hierro::Ok();
}

} // namespace

hierro::Status PostProcessPlugin::build(App& app) {
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Post-Processing",
      160,
      false,
      draw_post_process_debug_panel
    );
  });

  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status {
        return sync_post_process_passes(
          world,
          this->bloom_passes_,
          this->bloom_prefilter_pass_,
          this->tonemap_pass_
        );
      }
    )
    .in_set<ExtractPostProcessSet>()
    .after<ExtractCoreSet>()
    .after<ExtractAntiAliasingSet>();

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    return setup_post_process_passes(
      world,
      this->config_,
      this->bloom_passes_,
      this->bloom_prefilter_pass_,
      this->tonemap_pass_
    );
  }).in_set<render_startup_sets::PostProcess>();
  return hierro::Ok();
}

} // namespace hierro
