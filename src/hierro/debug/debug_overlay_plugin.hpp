#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/ui/ui_widgets.hpp"
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hierro {

class DebugOverlayPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  struct FrameStatsTracker {
    std::deque<float> samples;
    float window_duration = 0.f;
    float refresh_elapsed = 0.f;
    float display_fps_avg = 0.f;
    float display_fps_min = 0.f;
    float display_fps_max = 0.f;
    float display_frame_ms = 0.f;
    uint64_t last_frame_count = 0;
    bool has_frame = false;
    bool has_display = false;

    void record(float delta_seconds, uint64_t frame_count);
  };

  bool preview_enabled_ = false;
  bool show_inactive_passes_ = false;
  std::string selected_image_;
  std::unordered_map<std::string, float> timing_ema_;
  FrameStatsTracker frame_stats_;
  UiWidgetState ui_state_;
};

} // namespace hierro
