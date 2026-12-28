#include "hierro/scene/post/taa_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  float halton(uint64_t index, uint32_t base) {
    float result = 0.f;
    float fraction = 1.f / float(base);
    while (index > 0) {
      result += fraction * float(index % base);
      index /= base;
      fraction /= float(base);
    }
    return result;
  }

  struct alignas(16) TaaUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 prev_view_proj { 1.f };
    glm::vec4 params0 { 0.f }; // x=jitter.x, y=jitter.y, z=blend, w=enabled
    glm::vec4 params1 { 0.f }; // x=history_valid, y=mode
  };

  static_assert(sizeof(TaaUbo) == 160);

  struct TaaPush {
    uint32_t current_tex = UINT32_MAX;
    uint32_t current_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t history_tex = UINT32_MAX;
    uint32_t history_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  struct TaaState {
    hierro::Extent2D extent {};
    bool valid = false;
    bool active = false;
  };
} // namespace

TaaPlugin::TaaPlugin(TaaConfig config) : config_(std::move(config)) {}

std::string_view TaaPlugin::name() const {
  return "taa";
}

std::vector<PluginId> TaaPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

namespace {

struct TaaPassBindings {
  PassId& resolve_pass;
  PassId& copy_history_pass;
  ImageId& input_color;
  ImageId& output_color;
  ImageId& active_input;
  bool& registered;
};

void draw_taa_debug_panel(World& world, DebugUi& ui) {
  const auto camera = scene_internal::find_primary_camera_entity(world);
  if (camera == entt::null) {
    ui.text_muted("No active primary camera.");
    return;
  }
  auto* settings = world.registry().try_get<TemporalAntiAliasing>(camera);
  bool enabled = settings && settings->enabled;
  if (ui.checkbox("Enabled", enabled)) {
    if (!settings && enabled) {
      settings = &world.registry().emplace<TemporalAntiAliasing>(camera);
    }
    if (settings) {
      settings->enabled = enabled;
    }
  }
  if (!settings) {
    ui.text_muted("TemporalAntiAliasing is not attached to the primary camera.");
    return;
  }
  if (ui.slider_float("History weight", settings->history_weight, 0.5f, 0.99f)) {
    settings->blend_factor = 1.f - settings->history_weight;
  }
  ui.slider_float("Blend factor", settings->blend_factor, 0.01f, 0.5f);
  ui.text_muted("Higher history weight is softer; lower is sharper.");
}

void set_taa_passes_enabled(
  RenderGraph& graph,
  PassId resolve_pass,
  PassId copy_history_pass,
  bool enabled
) {
  if (auto* resolve = graph.pass(resolve_pass); resolve) {
    resolve->set_enabled(enabled);
  }
  if (auto* history = graph.pass(copy_history_pass); history) {
    history->set_enabled(enabled);
  }
}

std::string taa_skip_reason(const SceneTargets& targets) {
  const auto input_color = targets.hdr_color;
  const auto depth = targets.main_depth;
  if (
    input_color != ImageId{} && depth != ImageId{}
    && input_color != ImageId::swapchain() && targets.msaa_color == ImageId{}
  ) {
    return {};
  }
  std::string reason = "taa skipped:";
  if (input_color == ImageId{}) {
    reason += " missing scene color";
  }
  if (depth == ImageId{}) {
    reason += " missing scene depth";
  }
  if (input_color == ImageId::swapchain()) {
    reason += " color target is the swapchain";
  }
  if (targets.msaa_color != ImageId{}) {
    reason += " MSAA is enabled";
  }
  return reason;
}

hierro::Status extract_taa_frame(World& world, TaaPassBindings& bindings) {
  auto* camera = world.try_resource<FrameCamera>();
  if (!camera) {
    return hierro::Ok();
  }
  const auto& state = world.resource<TaaState>();
  auto* render = world.try_resource<RenderDevice>();
  if (!state.active || !render) {
    return hierro::Ok();
  }
  const auto camera_entity = scene_internal::find_primary_camera_entity(world);
  const auto* settings = camera_entity != entt::null
    ? world.registry().try_get<TemporalAntiAliasing>(camera_entity)
    : nullptr;
  auto& temporal = world.resource<FrameTemporalCamera>();
  auto& graph = render->graph();
  auto& targets = world.ensure_resource<SceneTargets>();
  if (bindings.registered) {
    bindings.active_input = targets.hdr_color;
    if (auto* resolve = graph.pass(bindings.resolve_pass); resolve) {
      resolve->set_dynamic_read(bindings.active_input);
    }
  }
  if (!settings || !settings->enabled) {
    temporal.history_valid = false;
    set_taa_passes_enabled(
      graph,
      bindings.resolve_pass,
      bindings.copy_history_pass,
      false
    );
    return hierro::Ok();
  }
  if (bindings.registered) {
    targets.hdr_color = bindings.output_color;
    set_taa_passes_enabled(
      graph,
      bindings.resolve_pass,
      bindings.copy_history_pass,
      true
    );
  }
  if (temporal.frame_index == 0) {
    temporal.prev_view_proj_unjittered = camera->view_proj_unjittered;
  }
  const uint32_t sample_index = static_cast<uint32_t>(temporal.frame_index % 16) + 1;
  const float jitter_x = halton(sample_index, 2) - 0.5f;
  const float jitter_y = halton(sample_index, 3) - 0.5f;
  glm::vec2 viewport(800.f, 600.f);
  if (auto* view_render = world.try_resource<RenderDevice>(); view_render) {
    const auto extent = view_render->graph().render_extent();
    if (extent.width > 0 && extent.height > 0) {
      viewport = glm::vec2(float(extent.width), float(extent.height));
      if (state.valid && state.extent != extent) {
        temporal.history_valid = false;
      }
    }
  }
  temporal.jitter_ndc = glm::vec2(jitter_x * 2.f / viewport.x, jitter_y * 2.f / viewport.y);
  camera->proj[2][0] += temporal.jitter_ndc.x;
  camera->proj[2][1] += temporal.jitter_ndc.y;
  ++temporal.frame_index;
  return hierro::Ok();
}

hierro::Status execute_taa_resolve(
  World& world,
  RenderContext& ctx,
  const ImageId* active_input,
  ImageId fallback_input,
  ImageId depth,
  ImageId taa_history
) {
  auto& state = world.resource<TaaState>();
  auto& camera = world.resource<FrameCamera>();
  auto& temporal = world.resource<FrameTemporalCamera>();
  const auto camera_entity = scene_internal::find_primary_camera_entity(world);
  const auto* settings = camera_entity != entt::null
    ? world.registry().try_get<TemporalAntiAliasing>(camera_entity)
    : nullptr;
  const bool enabled = settings && settings->enabled;
  const auto extent = ctx.extent();
  const bool history_valid = enabled && state.valid && state.extent == extent
    && temporal.history_valid;
  if (enabled) {
    state.extent = extent;
    state.valid = true;
  }
  const ImageId source = active_input && *active_input != ImageId{}
    ? *active_input
    : fallback_input;
  HIERRO_ASSIGN_OR_RETURN(auto current, ctx.sampled(source));
  HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
  HIERRO_ASSIGN_OR_RETURN(auto history, ctx.sampled(taa_history));
  TaaUbo ubo;
  ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
  ubo.prev_view_proj = temporal.prev_view_proj_unjittered;
  ubo.params0 = glm::vec4(
    temporal.jitter_ndc.x,
    temporal.jitter_ndc.y,
    enabled ? settings->blend_factor : 0.f,
    enabled ? 1.f : 0.f
  );
  ubo.params1 = glm::vec4(
    history_valid ? 1.f : 0.f,
    0.f,
    1.f / float(std::max(1u, extent.width)),
    1.f / float(std::max(1u, extent.height))
  );
  HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
  ctx.push_data(
    TaaPush {
      current.image,
      current.sampler,
      depth_image.image,
      depth_image.sampler,
      history.image,
      history.sampler,
      ubo_address,
    }
  );
  ctx.draw(3);
  temporal.history_valid = enabled;
  if (enabled) {
    temporal.prev_view_proj_unjittered = camera.view_proj_unjittered;
  }
  return hierro::Ok();
}

hierro::Status setup_taa_passes(
  World& world,
  const TaaConfig& config,
  TaaPassBindings& bindings
) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::Ok();
  }
  auto& graph = render->graph();
  auto& targets = world.ensure_resource<SceneTargets>();
  const auto input_color = targets.hdr_color;
  const auto depth = targets.main_depth;
  std::string skip_reason = taa_skip_reason(targets);
  if (!skip_reason.empty()) {
    graph.add_diagnostic(std::move(skip_reason));
    return hierro::Ok();
  }
  World* world_ptr = &world;
  const auto taa_output = graph.add_color_target(config.color_format);
  const auto taa_history = graph.add_color_target(config.color_format);
  graph.export_image(taa_history);
  targets.hdr_color = taa_output;

  auto& resolve = graph.add_pass("taa_resolve");
  resolve.set_phase(render_phases::kPostLighting);
  bindings.resolve_pass = resolve.id();
  resolve.set_dynamic_read(input_color);
  resolve.read(depth, taa_history);
  resolve.write_color(
    ColorAttachment { taa_output, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
  );
  HIERRO_RETURN_IF_ERROR(resolve.attach_pipeline(
    config.shader_path,
    GraphicsPipelineState { .cull_mode = CullMode::eNone }
  ));
  ImageId* active_input_ptr = &bindings.active_input;
  resolve.on_execute(
    [world_ptr, active_input_ptr, input_color, depth, taa_history](
      RenderContext& ctx
    ) -> hierro::Status {
      return execute_taa_resolve(
        *world_ptr,
        ctx,
        active_input_ptr,
        input_color,
        depth,
        taa_history
      );
    }
  );

  auto& history = graph.add_copy_pass("taa_copy_history", taa_output, taa_history);
  history.set_phase(render_phases::kPostLighting);
  bindings.copy_history_pass = history.id();
  history.set_enabled(false);

  bindings.input_color = input_color;
  bindings.output_color = taa_output;
  bindings.registered = true;
  world.resource<TaaState>().active = true;
  return hierro::Ok();
}

} // namespace

hierro::Status TaaPlugin::build(App& app) {
  app.world().ensure_resource<TaaState>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Anti-Aliasing (TAA)",
      150,
      false,
      draw_taa_debug_panel
    );
  });

  app.world().ensure_resource<FrameTemporalCamera>();
  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status {
        TaaPassBindings bindings {
          this->resolve_pass_,
          this->copy_history_pass_,
          this->input_color_,
          this->output_color_,
          this->active_input_,
          this->registered_,
        };
        return extract_taa_frame(world, bindings);
      }
    )
    .in_set<ExtractAntiAliasingSet>()
    .after<ExtractCoreSet>()
    .after<ExtractSsgiSet>();

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    TaaPassBindings bindings {
      this->resolve_pass_,
      this->copy_history_pass_,
      this->input_color_,
      this->output_color_,
      this->active_input_,
      this->registered_,
    };
    return setup_taa_passes(world, this->config_, bindings);
  }).in_set<render_startup_sets::AntiAliasing>();
  return hierro::Ok();
}

} // namespace hierro
