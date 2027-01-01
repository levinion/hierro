#include "hierro/debug/debug_overlay_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/core/input/input.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/app/shader_hot_reload_plugin.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  std::string format(std::string_view fmt, double value) {
    char buffer[160];
    std::snprintf(buffer, sizeof(buffer), std::string(fmt).c_str(), value);
    return buffer;
  }

  std::string format_fps(float avg, float min, float max) {
    char buffer[160];
    std::snprintf(buffer, sizeof(buffer), "FPS: %.0f  (min %.0f / max %.0f)", avg, min, max);
    return buffer;
  }

  std::string format_extents(Extent2D display, Extent2D render) {
    char buffer[128];
    std::snprintf(
      buffer,
      sizeof(buffer),
      "Display: %ux%u | Render: %ux%u",
      display.width,
      display.height,
      render.width,
      render.height
    );
    return buffer;
  }
} // namespace

std::string_view DebugOverlayPlugin::name() const {
  return "debug_overlay";
}

std::vector<PluginId> DebugOverlayPlugin::requires_plugins() const {
  return { plugin_id<UiRenderPlugin>() };
}
namespace {

void draw_render_resolution_combo(RenderGraph& graph, DebugUi& ui) {
  static constexpr std::array<std::string_view, 5> kResolutionLabels {
    "Native",
    "2560x1440",
    "1920x1080",
    "1600x900",
    "1280x720",
  };
  static constexpr std::array<Extent2D, 5> kResolutionValues {
    Extent2D { 0, 0 },
    Extent2D { 2560, 1440 },
    Extent2D { 1920, 1080 },
    Extent2D { 1600, 900 },
    Extent2D { 1280, 720 },
  };
  const auto explicit_extent = graph.explicit_render_extent();
  int resolution_index = explicit_extent ? -1 : 0;
  if (explicit_extent) {
    for (size_t i = 1; i < kResolutionValues.size(); ++i) {
      if (kResolutionValues[i] == *explicit_extent) {
        resolution_index = static_cast<int>(i);
        break;
      }
    }
  }
  if (ui.combo("Render Resolution", resolution_index, kResolutionLabels)) {
    if (resolution_index >= 0 && size_t(resolution_index) < kResolutionValues.size()) {
      const auto selected = kResolutionValues[size_t(resolution_index)];
      graph.set_render_extent(
        selected.width == 0 || selected.height == 0
          ? std::nullopt
          : std::optional<Extent2D> { selected }
      );
    }
  }
}

void draw_render_scale_combo(RenderGraph& graph, DebugUi& ui) {
  static constexpr std::array<std::string_view, 5> kScaleLabels {
    "100%",
    "85%",
    "75%",
    "67%",
    "50%",
  };
  static constexpr std::array<float, 5> kScaleValues { 1.0f, 0.85f, 0.75f, 0.67f, 0.5f };
  int scale_index = -1;
  if (!graph.explicit_render_extent()) {
    for (size_t i = 0; i < kScaleValues.size(); ++i) {
      if (std::fabs(graph.render_scale() - kScaleValues[i]) < 0.0001f) {
        scale_index = static_cast<int>(i);
        break;
      }
    }
  }
  if (ui.combo("Render Scale", scale_index, kScaleLabels)) {
    if (scale_index >= 0 && size_t(scale_index) < kScaleValues.size()) {
      graph.set_render_scale(kScaleValues[size_t(scale_index)]);
    }
  }
}

void draw_present_mode_combo(Renderer& renderer, DebugUi& ui) {
  static constexpr std::array<std::string_view, 3> kPresentModeLabels {
    "Fifo",
    "Immediate",
    "Mailbox",
  };
  const auto current_present_mode = renderer.present_mode();
  int present_mode_index = current_present_mode == PresentMode::eFifo ? 0
    : current_present_mode == PresentMode::eImmediate               ? 1
    : current_present_mode == PresentMode::eMailbox                 ? 2
                                                                    : -1;
  if (ui.combo("Present Mode", present_mode_index, kPresentModeLabels)) {
    if (present_mode_index >= 0 && size_t(present_mode_index) < kPresentModeLabels.size()) {
      (void)renderer.set_present_mode(
        present_mode_index == 0 ? PresentMode::eFifo
        : present_mode_index == 1 ? PresentMode::eImmediate
                                  : PresentMode::eMailbox
      );
    }
  }
}

void draw_gpu_timings_section(
  Renderer& renderer,
  std::unordered_map<std::string, float>& timing_ema,
  DebugUi& ui
) {
  ui.push_id("gpu_timings");
  if (ui.collapsing_header("GPU Timings", true)) {
    if (!renderer.gpu_timings_supported()) {
      ui.text_muted("GPU timestamps unavailable");
    } else {
      ui.text(format("Total: %.3f ms", renderer.total_gpu_ms()));
      for (const auto& timing : renderer.pass_timings()) {
        auto found = timing_ema.find(timing.name);
        if (found == timing_ema.end()) {
          found = timing_ema.emplace(timing.name, timing.gpu_ms).first;
        } else {
          found->second = glm::mix(found->second, timing.gpu_ms, 0.1f);
        }
        const float total = std::max(renderer.total_gpu_ms(), 0.0001f);
        char timing_label[160];
        std::snprintf(
          timing_label,
          sizeof(timing_label),
          "%s  %.3f ms",
          timing.name.c_str(),
          found->second
        );
        ui.progress_bar(found->second / total, timing_label);
      }
    }
  }
  ui.pop_id();
}

void draw_shader_hot_reload_section(World& world, DebugUi& ui) {
  if (auto* reload = world.try_resource<ShaderHotReloadStatus>(); reload) {
    ui.push_id("shaders");
    if (ui.collapsing_header("Shaders")) {
      char reloads[80];
      std::snprintf(reloads, sizeof(reloads), "Reloads: %u", reload->total_reloads);
      ui.text(reloads);
      char last[128];
      std::snprintf(
        last,
        sizeof(last),
        "Last: %u reloaded / %u failed",
        reload->last_reloaded_count,
        reload->last_failed_count
      );
      ui.text(last);
      if (!reload->last_error.empty()) {
        ui.text("Error: " + reload->last_error);
      }
      if (ui.button("Reload Shaders (F5)")) {
        reload->request_reload = true;
      }
    }
    ui.pop_id();
  }
}

void draw_performance_panel(
  World& world,
  std::unordered_map<std::string, float>& timing_ema,
  DebugUi& ui
) {
  if (const auto* frame_stats = world.try_resource<FrameStats>(); frame_stats) {
    ui.text(format_fps(
      frame_stats->fps_avg,
      frame_stats->fps_min,
      frame_stats->fps_max
    ));
    ui.text(format("Frame: %.2f ms", frame_stats->frame_ms));
  }

  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return;
  }
  auto& renderer = render->get_renderer();
  auto& graph = render->graph();
  ui.text(format_extents(renderer.get_extent(), graph.render_extent()));
  draw_render_resolution_combo(graph, ui);
  draw_render_scale_combo(graph, ui);
  draw_present_mode_combo(renderer, ui);

  const auto stats = render->resources().stats();
  ui.text(
    "GPU Resources: " + std::to_string(stats.meshes) + " meshes, "
    + std::to_string(stats.textures) + " textures, " + std::to_string(stats.buffers)
    + " buffers"
  );
  draw_gpu_timings_section(renderer, timing_ema, ui);
  draw_shader_hot_reload_section(world, ui);
}

void draw_graph_inspector_panel(
  World& world,
  bool& show_inactive_passes,
  std::string& selected_image,
  bool& preview_enabled,
  DebugUi& ui
) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return;
  }
  auto& graph = render->graph();
  const auto passes = graph.pass_infos();
  std::unordered_set<ImageId> active_writes;
  for (const auto& pass : passes) {
    if (pass.enabled && !pass.culled) {
      active_writes.insert(pass.writes.begin(), pass.writes.end());
    }
  }
  const auto images = graph.debug_images();
  std::vector<RenderGraph::DebugImageEntry> usable;
  std::vector<std::string_view> items;
  usable.reserve(images.size());
  items.reserve(images.size());
  for (const auto& image : images) {
    if (
      image.id == ImageId::swapchain() || graph.image_samples(image.id) != SampleCount::e1
      || !graph.image_extent(image.id).has_value()
      || (!show_inactive_passes && !active_writes.contains(image.id))
    ) {
      continue;
    }
    usable.push_back(image);
    items.push_back(usable.back().name);
  }
  ui.checkbox("Show inactive", show_inactive_passes);
  int selected = -1;
  for (size_t i = 0; i < usable.size(); ++i) {
    if (usable[i].name == selected_image) {
      selected = static_cast<int>(i);
      break;
    }
  }
  if (!items.empty() && ui.combo("Image", selected, items) && selected >= 0) {
    selected_image = usable[static_cast<size_t>(selected)].name;
  }
  ui.checkbox("Preview", preview_enabled);
  const auto& outputs = world.ensure_resource<RenderOutputs>();
  auto* preview_pass = graph.pass(outputs.ui_overlay_pass);
  const auto found = std::find_if(
    usable.begin(),
    usable.end(),
    [&selected_image](const RenderGraph::DebugImageEntry& entry) {
      return entry.name == selected_image;
    }
  );
  if (preview_enabled && found != usable.end()) {
    const auto extent = graph.image_extent(found->id);
    if (extent) {
      if (preview_pass) {
        preview_pass->set_dynamic_read(found->id);
      }
      char size_label[96];
      std::snprintf(
        size_label,
        sizeof(size_label),
        "%s  %ux%u",
        found->name.c_str(),
        extent->width,
        extent->height
      );
      ui.text(size_label);
      const float scale = std::min(1.f, 320.f / float(std::max(extent->width, 1u)));
      ui.graph_image(
        found->name,
        uint32_t(float(extent->width) * scale),
        uint32_t(float(extent->height) * scale)
      );
    }
  } else if (preview_pass) {
    preview_pass->set_dynamic_read(ImageId{});
  }

  ui.push_id("passes");
  if (ui.collapsing_header("Passes")) {
    for (const auto& pass : passes) {
      if (!show_inactive_passes && (!pass.enabled || pass.culled)) {
        continue;
      }
      const char* state = pass.culled ? " [culled]" : (!pass.enabled ? " [disabled]" : "");
      ui.text(pass.name + std::string(state));
    }
  }
  ui.pop_id();
  ui.push_id("diagnostics");
  if (ui.collapsing_header("Diagnostics")) {
    if (graph.diagnostics().empty()) {
      ui.text_muted("No skipped optional passes");
    } else {
      for (const auto& message : graph.diagnostics()) {
        ui.text(message);
      }
    }
  }
  ui.pop_id();
}

void render_debug_overlay_window(World& world, DebugUiTree& ui_tree) {
  auto& state = world.ensure_resource<DebugOverlayState>();
  if (auto* registry = world.try_resource<DebugPanelRegistry>(); registry) {
    ui_tree.render(world, registry->panels(), state.visible);
  } else {
    ui_tree.render(world, {}, state.visible);
  }
}

} // namespace

hierro::Status DebugOverlayPlugin::build(App& app) {
  // Ensure plugin-owned Startup registration sees the registry even though the
  // overlay itself is typically built last.
  app.world().ensure_resource<DebugPanelRegistry>();
  app.add_system(Stage::Update, [this](World& world) -> hierro::Status {
    if (auto* input = world.try_resource<Input>(); input && input->just_pressed(Key::F1)) {
      auto& state = world.ensure_resource<DebugOverlayState>();
      state.visible = !state.visible;
    }
    render_debug_overlay_window(world, this->ui_tree_);
    return hierro::Ok();
  });

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto& registry = world.ensure_resource<DebugPanelRegistry>();
    registry.add_panel("Performance & GPU", 0, true, [this](World& world, DebugUi& ui) {
      draw_performance_panel(world, this->timing_ema_, ui);
    });
    registry.add_panel("RenderGraph Inspector", 10, false, [this](World& world, DebugUi& ui) {
      draw_graph_inspector_panel(
        world,
        this->show_inactive_passes_,
        this->selected_image_,
        this->preview_enabled_,
        ui
      );
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
