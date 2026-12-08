#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/post/hiz_plugin.hpp"
#include <algorithm>
#include <utility>

namespace hierro {
namespace {
  scene_internal::ScreenSpaceEffectConfig make_config(const SsrConfig& source) {
    return {
      .pass_prefix = "ssr",
      .raw_image_name = std::string(graph_slots::kSsrRaw),
      .input_color_name = source.input_color_name,
      .depth_input_name = source.depth_input_name,
      .normal_input_name = source.normal_input_name,
      .albedo_input_name = source.albedo_input_name,
      .hiz_input_name = source.hiz_input_name,
      .output_color_name = source.output_color_name,
      .color_format = source.color_format,
      .raw_divisor = 2,
      .trace_shader_path = source.trace_shader_path,
      .denoise_shader_path = source.denoise_shader_path,
      .composite_shader_path = source.composite_shader_path,
    };
  }

  scene_internal::ScreenSpaceParams make_params() {
    scene_internal::ScreenSpaceParams params;
    params.trace = [](World& world, const scene_internal::ScreenSpaceFrameInfo& info) {
      const auto& settings = world.resource<SsrSettings>();
      return scene_internal::ScreenSpaceUboPair {
        glm::vec4(
          settings.max_distance,
          settings.thickness,
          settings.max_roughness,
          float(info.frame_index)
        ),
        glm::vec4(
          info.has_normal ? 1.f : 0.f,
          float(std::clamp(settings.max_steps, 1u, 48u)),
          settings.enabled ? 1.f : 0.f,
          0.f
        ),
      };
    };
    params.denoise = [](World& world, const scene_internal::ScreenSpaceFrameInfo& info) {
      const auto& settings = world.resource<SsrSettings>();
      const auto extent = world.resource<RenderDevice>().get_renderer().get_extent();
      return scene_internal::ScreenSpaceUboPair {
        glm::vec4(
          settings.temporal_blend,
          info.history_valid ? 1.f : 0.f,
          info.has_normal ? 1.f : 0.f,
          0.f
        ),
        glm::vec4(
          1.f / float(std::max(extent.width, 1u)),
          1.f / float(std::max(extent.height, 1u)),
          1.f / float(std::max(info.pass_extent.width, 1u)),
          1.f / float(std::max(info.pass_extent.height, 1u))
        ),
      };
    };
    params.composite = [](World& world, const scene_internal::ScreenSpaceFrameInfo& info) {
      const auto& settings = world.resource<SsrSettings>();
      return scene_internal::ScreenSpaceUboPair {
        glm::vec4(settings.intensity, settings.max_roughness, settings.debug_only ? 1.f : 0.f, 0.f),
        glm::vec4(
          info.has_normal ? 1.f : 0.f,
          info.has_albedo ? 1.f : 0.f,
          settings.enabled ? 1.f : 0.f,
          0.f
        ),
      };
    };
    return params;
  }
} // namespace

struct SsrPlugin::State final: scene_internal::ScreenSpaceEffectState {};

SsrPlugin::SsrPlugin(SsrConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

SsrPlugin::~SsrPlugin() = default;

std::string_view SsrPlugin::name() const {
  return "ssr";
}

std::optional<std::string_view> SsrPlugin::slot() const {
  return "ssr";
}

std::vector<PluginId> SsrPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>(), plugin_id<HiZPlugin>() };
}

std::vector<std::string_view> SsrPlugin::after_slots() const {
  return { "main_renderer", "skybox", "hiz" };
}

hierro::Status SsrPlugin::build(App& app) {
  app.world().ensure_resource<SsrSettings>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "SSR", 180, false, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<SsrSettings>();
      if (!settings) {
        return;
      }
      std::array<std::string_view, 3> presets { "Off", "Performance", "Quality" };
      int preset = static_cast<int>(settings->preset);
      if (ui.combo("Preset", preset, presets)) {
        apply_preset(*settings, static_cast<SsrPreset>(preset));
      }
      ui.checkbox("Enabled", settings->enabled);
      ui.slider_float("Intensity", settings->intensity, 0.f, 2.f);
      ui.slider_float("Max distance", settings->max_distance, 1.f, 100.f);
      ui.slider_float("Max roughness", settings->max_roughness, 0.f, 1.f);
      int steps = static_cast<int>(settings->max_steps);
      if (ui.slider_int("Max steps", steps, 1, 48)) {
        settings->max_steps = static_cast<uint32_t>(steps);
      }
      ui.checkbox("Debug mask", settings->debug_only);
    });
  });
  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status {
        auto& settings = world.resource<SsrSettings>();
        auto* camera = world.try_resource<FrameCamera>();
        if (!camera || camera->entity == entt::null) {
          settings.enabled = false;
          scene_internal::set_screen_space_active(
            world,
            make_config(this->config_),
            *this->state_,
            false
          );
          return hierro::Ok();
        }
        const auto key = static_cast<uint32_t>(entt::to_integral(camera->entity));
        auto* reflections = world.registry().try_get<ScreenSpaceReflections>(camera->entity);
        if (!reflections) {
          this->synced_reflections_.erase(key);
          settings.enabled = false;
        } else {
          const auto found = this->synced_reflections_.find(key);
          if (found == this->synced_reflections_.end() || !(found->second == *reflections)) {
            settings.enabled = reflections->enabled;
            this->synced_reflections_.insert_or_assign(key, *reflections);
          }
        }
        scene_internal::set_screen_space_active(
          world,
          make_config(this->config_),
          *this->state_,
          settings.enabled
        );
        return hierro::Ok();
      }
    )
    .after<ExtractCoreSet>();
  scene_internal::build_screen_space_trace(
    app,
    make_config(this->config_),
    *this->state_,
    make_params()
  )
    .in_set<SsrTraceSet>();
  scene_internal::build_screen_space_resolve(
    app,
    make_config(this->config_),
    *this->state_,
    make_params()
  )
    .in_set<SsrResolveSet>()
    .after<SsrTraceSet>()
    .after<SsrFallbackSet>();
  return hierro::Ok();
}

} // namespace hierro
