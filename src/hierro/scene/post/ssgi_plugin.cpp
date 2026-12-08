#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/post/hiz_plugin.hpp"
#include <algorithm>
#include <utility>

namespace hierro {
namespace {
  scene_internal::ScreenSpaceEffectConfig make_config(const SsgiConfig& source) {
    return {
      .pass_prefix = "ssgi",
      .raw_image_name = std::string(graph_slots::kSsgiRaw),
      .input_color_name = source.input_color_name,
      .depth_input_name = source.depth_input_name,
      .normal_input_name = source.normal_input_name,
      .albedo_input_name = source.albedo_input_name,
      .hiz_input_name = source.hiz_input_name,
      .hiz_fallback_name = std::string(graph_slots::kHiZ0),
      .output_color_name = source.output_color_name,
      .color_format = source.color_format,
      .raw_divisor = 4,
      .trace_shader_path = source.trace_shader_path,
      .denoise_shader_path = source.denoise_shader_path,
      .composite_shader_path = source.composite_shader_path,
    };
  }

  scene_internal::ScreenSpaceParams make_params() {
    scene_internal::ScreenSpaceParams params;
    params.trace = [](World& world, const scene_internal::ScreenSpaceFrameInfo& info) {
      const auto& settings = world.resource<SsgiSettings>();
      return scene_internal::ScreenSpaceUboPair {
        glm::vec4(
          settings.max_distance,
          settings.thickness,
          float(info.frame_index),
          info.has_normal ? 1.f : 0.f
        ),
        glm::vec4(
          float(std::clamp(settings.max_steps, 1u, 48u)),
          settings.enabled ? 1.f : 0.f,
          0.f,
          0.f
        ),
      };
    };
    params.denoise = [](World& world, const scene_internal::ScreenSpaceFrameInfo& info) {
      const auto& settings = world.resource<SsgiSettings>();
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
      const auto& settings = world.resource<SsgiSettings>();
      return scene_internal::ScreenSpaceUboPair {
        glm::vec4(settings.intensity, settings.debug_only ? 1.f : 0.f, 0.f, 0.f),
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

struct SsgiPlugin::State final: scene_internal::ScreenSpaceEffectState {};

SsgiPlugin::SsgiPlugin(SsgiConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

SsgiPlugin::~SsgiPlugin() = default;

std::string_view SsgiPlugin::name() const {
  return "ssgi";
}

std::optional<std::string_view> SsgiPlugin::slot() const {
  return "ssgi";
}

std::vector<PluginId> SsgiPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>(), plugin_id<HiZPlugin>() };
}

std::vector<std::string_view> SsgiPlugin::after_slots() const {
  return { "main_renderer", "skybox", "hiz", "ssr" };
}

hierro::Status SsgiPlugin::build(App& app) {
  app.world().ensure_resource<SsgiSettings>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "SSGI", 190, false, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<SsgiSettings>();
      if (!settings) {
        return;
      }
      std::array<std::string_view, 3> presets { "Off", "Performance", "Quality" };
      int preset = static_cast<int>(settings->preset);
      if (ui.combo("Preset", preset, presets)) {
        apply_preset(*settings, static_cast<SsgiPreset>(preset));
      }
      ui.checkbox("Enabled", settings->enabled);
      ui.slider_float("Intensity", settings->intensity, 0.f, 2.f);
      ui.slider_float("Max distance", settings->max_distance, 1.f, 100.f);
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
        auto& settings = world.resource<SsgiSettings>();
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
        auto* gi = world.registry().try_get<ScreenSpaceGi>(camera->entity);
        if (!gi) {
          this->synced_gi_.erase(key);
          settings.enabled = false;
        } else {
          const auto found = this->synced_gi_.find(key);
          if (found == this->synced_gi_.end() || !(found->second == *gi)) {
            settings.enabled = gi->enabled;
            this->synced_gi_.insert_or_assign(key, *gi);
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
    .in_set<SsgiTraceSet>();
  scene_internal::build_screen_space_resolve(
    app,
    make_config(this->config_),
    *this->state_,
    make_params()
  )
    .in_set<SsgiResolveSet>()
    .after<SsgiTraceSet>()
    .after<SsgiFallbackSet>();
  return hierro::Ok();
}

} // namespace hierro
