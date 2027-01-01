#include "hierro/app/default_plugins.hpp"
#include "hierro/core/asset/asset_server.hpp"
#include "hierro/core/ecs/events.hpp"
#include "hierro/core/input/input.hpp"
#include "hierro/core/spatial/time.hpp"
#ifdef HIERRO_AUDIO
  #include "hierro/audio/audio_plugin.hpp"
#endif
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/app/render_resolution.hpp"
#include "hierro/render/app/shader_hot_reload_plugin.hpp"
#include "hierro/scene/pbr/pbr_plugin.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include "hierro/ui/ui_tree.hpp"
#include "hierro/window/window_plugin.hpp"
#ifdef HIERRO_DEBUG_UI
  #include "hierro/debug/debug_plugins.hpp"
#endif
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace hierro {
namespace {
  std::string_view trim_ascii(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())) != 0) {
      value.remove_prefix(1);
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())) != 0) {
      value.remove_suffix(1);
    }
    return value;
  }

  bool env_is_truthy(const char* value) {
    if (!value) {
      return false;
    }
    const auto trimmed = trim_ascii(value);
    if (trimmed.empty()) {
      return false;
    }
    std::string_view lower = trimmed;
    char buffer[16] {};
    if (lower.size() >= sizeof(buffer)) {
      return false;
    }
    for (size_t i = 0; i < lower.size(); ++i) {
      buffer[i] = static_cast<char>(
        std::tolower(static_cast<unsigned char>(lower[i]))
      );
    }
    const std::string_view normalized(buffer, lower.size());
    return normalized == "1" || normalized == "true" || normalized == "yes";
  }

  std::optional<uint32_t> parse_positive_u32(std::string_view text) {
    text = trim_ascii(text);
    if (text.empty()) {
      return std::nullopt;
    }
    uint32_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc {} || result.ptr != text.data() + text.size() || value == 0) {
      return std::nullopt;
    }
    return value;
  }

  std::optional<float> parse_positive_float(std::string_view text) {
    text = trim_ascii(text);
    if (text.empty()) {
      return std::nullopt;
    }
    const std::string value(text);
    char* end = nullptr;
    errno = 0;
    const double parsed = std::strtod(value.c_str(), &end);
    if (
      errno == ERANGE || end != value.c_str() + value.size() || !std::isfinite(parsed)
      || parsed <= 0.0 || parsed > double(std::numeric_limits<float>::max())
    ) {
      return std::nullopt;
    }
    return static_cast<float>(parsed);
  }

  class HeadlessFrameLimitPlugin final: public Plugin {
  public:
    explicit HeadlessFrameLimitPlugin(uint32_t frames) : remaining_(frames) {}

    std::string_view name() const override {
      return "headless_frame_limit";
    }

    hierro::Status build(App& app) override {
      app.add_system(Stage::Last, [this](World& world) -> hierro::Status {
        if (this->remaining_ > 0) {
          --this->remaining_;
        }
        if (this->remaining_ == 0) {
          world.send_event(AppExit { 0 });
        }
        return hierro::Ok();
      });
      return hierro::Ok();
    }

  private:
    uint32_t remaining_;
  };
} // namespace

DefaultPlugins DefaultPlugins::headless(Extent2D extent) const {
  DefaultPlugins copy = *this;
  copy.headless_ = true;
  copy.headless_extent_ = extent;
  return copy;
}

#ifdef HIERRO_HAS_IPC
DefaultPlugins DefaultPlugins::remote(RemoteConfig config) const {
  DefaultPlugins copy = *this;
  copy.remote_explicit_ = true;
  copy.remote_config_ = std::move(config);
  return copy;
}
#endif

PluginGroupBuilder DefaultPlugins::build() const {
  bool headless = this->headless_;
  if (env_is_truthy(std::getenv("HIERRO_HEADLESS"))) {
    headless = true;
  }
  Extent2D headless_extent = this->headless_extent_;
  float headless_scale = 1.f;
  std::optional<float> headless_dt;
  if (headless) {
    if (const char* env = std::getenv("HIERRO_HEADLESS_EXTENT"); env && *env != '\0') {
      const auto parsed = parse_render_resolution(env);
      if (parsed.valid && parsed.extent) {
        headless_extent = *parsed.extent;
      } else {
        log::warn(
          "app",
          "Ignoring invalid HIERRO_HEADLESS_EXTENT '{}'; using 1280x720",
          env
        );
        headless_extent = Extent2D { 1280, 720 };
      }
    }
    if (headless_extent.width == 0 || headless_extent.height == 0) {
      log::warn("app", "Ignoring zero headless extent; using 1280x720");
      headless_extent = Extent2D { 1280, 720 };
    }
    if (const char* env = std::getenv("HIERRO_HEADLESS_SCALE"); env && *env != '\0') {
      if (const auto parsed = parse_positive_float(env); parsed) {
        headless_scale = *parsed;
      } else {
        log::warn(
          "app",
          "Ignoring invalid HIERRO_HEADLESS_SCALE '{}'; expected a positive number",
          env
        );
      }
    }
    if (const char* env = std::getenv("HIERRO_HEADLESS_DT"); env && *env != '\0') {
      if (const auto parsed = parse_positive_float(env); parsed) {
        headless_dt = *parsed;
      } else {
        log::warn(
          "app",
          "Ignoring invalid HIERRO_HEADLESS_DT '{}'; expected a positive number",
          env
        );
      }
    }
  }

  RenderConfig render_config;
  if (headless) {
    render_config.width = headless_extent.width;
    render_config.height = headless_extent.height;
    render_config.headless_content_scale = headless_scale;
  }

  PluginGroupBuilder builder;
  builder.add<LogPlugin>()
    .add<TimePlugin>(headless_dt)
    .add<InputPlugin>()
    .add<AssetPlugin>()
#ifdef HIERRO_AUDIO
    .add<AudioPlugin>()
#endif
    .add<WindowPlugin>()
    .add<RenderPlugin>(render_config)
    .add<ShaderHotReloadPlugin>()
    .add<PbrPlugin>()
    .add<UiTreePlugin>()
    .add<UiRenderPlugin>();
#ifdef HIERRO_HAS_IPC
  RemoteConfig remote_config = this->remote_config_;
  if (!this->remote_explicit_) {
    const char* socket_env = std::getenv("HIERRO_REMOTE_SOCKET");
    const bool socket_env_set = socket_env != nullptr && *socket_env != '\0';
    remote_config.enabled =
      env_is_truthy(std::getenv("HIERRO_REMOTE")) || socket_env_set || headless;
  }
  builder.add<RemotePlugin>(std::move(remote_config));
#endif
#ifdef HIERRO_DEBUG_UI
  if (!headless) {
    add_debug_plugins(builder);
  }
#endif
  if (headless) {
    builder.disable<WindowPlugin>();
#ifdef HIERRO_AUDIO
    builder.disable<AudioPlugin>();
#endif
    if (const char* frame_env = std::getenv("HIERRO_HEADLESS_FRAMES");
        frame_env && *frame_env != '\0') {
      if (const auto frames = parse_positive_u32(frame_env); frames) {
        builder.add<HeadlessFrameLimitPlugin>(*frames);
      } else {
        log::warn(
          "app",
          "Ignoring invalid HIERRO_HEADLESS_FRAMES '{}'; expected a positive integer",
          frame_env
        );
      }
    }
  }
  return builder;
}

} // namespace hierro
