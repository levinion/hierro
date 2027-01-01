#include "hierro/render/app/shader_hot_reload_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/input/input.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include <algorithm>
#include <chrono>
#include <utility>

namespace hierro {

ShaderHotReloadPlugin::ShaderHotReloadPlugin(ShaderHotReloadConfig config) :
  config_(std::move(config)) {}

std::string_view ShaderHotReloadPlugin::name() const {
  return "shader_hot_reload";
}

std::vector<PluginId> ShaderHotReloadPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>() };
}

hierro::Status ShaderHotReloadPlugin::build(App& app) {
  app.world().ensure_resource<ShaderHotReloadConfig>(this->config_);
  app.world().ensure_resource<ShaderHotReloadStatus>();
#if !HIERRO_ENABLE_HOT_RELOAD
  (void)this;
  return hierro::Ok();
#else
  this->last_poll_ = std::chrono::steady_clock::now();

  app.add_system(Stage::PreUpdate, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    auto* status = world.try_resource<ShaderHotReloadStatus>();
    if (!render || !status) {
      return hierro::Ok();
    }

    const auto now = std::chrono::steady_clock::now();
    const float elapsed = std::chrono::duration<float>(now - this->last_poll_).count();
    const float interval = std::max(this->config_.poll_interval_seconds, 0.01f);
    bool force = status->request_reload;
    if (this->config_.enable_hotkey_f5) {
      const auto* input = world.try_resource<Input>();
      if (input && input->just_pressed(Key::F5)) {
        force = true;
      }
    }
    status->request_reload = false;
    if (!force && elapsed < interval) {
      return hierro::Ok();
    }
    this->last_poll_ = now;

    auto result = render->get_renderer().reload_modified_pipelines(force);
    if (!result) {
      status->last_failed_count = 1;
      status->last_error = result.error().message;
      return hierro::Ok();
    }
    status->last_reloaded_count = result->reloaded_pipelines;
    status->last_failed_count = result->failed_pipelines;
    status->total_reloads += result->reloaded_pipelines;
    status->last_error = result->last_error;
    return hierro::Ok();
  });
  return hierro::Ok();
#endif
}

} // namespace hierro
