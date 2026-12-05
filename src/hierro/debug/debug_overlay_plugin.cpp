#include "hierro/debug/debug_overlay_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/debug/imgui_plugin.hpp"
#include "hierro/debug/imgui_texture.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/shader_hot_reload_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <string>
#include <vector>

namespace hierro {

std::string_view DebugOverlayPlugin::name() const {
  return "debug_overlay";
}

std::vector<PluginId> DebugOverlayPlugin::requires_plugins() const {
  return { plugin_id<ImGuiPlugin>() };
}

hierro::Status DebugOverlayPlugin::build(App& app) {
  app.add_system(Stage::Update, [](World& world) -> hierro::Status {
    if (auto* input = world.try_resource<Input>(); input && input->just_pressed(Key::F1)) {
      auto& state = world.ensure_resource<DebugOverlayState>();
      state.visible = !state.visible;
    }
    return hierro::Ok();
  });

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto& registry = world.ensure_resource<DebugPanelRegistry>();
    registry.add_panel("Performance & GPU", 0, true, [this](World& world, DebugUi&) {
      if (const auto* time = world.try_resource<Time>(); time) {
        const float fps = time->delta_seconds > 0.00001f ? 1.f / time->delta_seconds : 0.f;
        ImGui::Text("FPS: %.1f", fps);
        ImGui::Text("Frame: %.2f ms", time->delta_seconds * 1000.f);
      }

      auto* render = world.try_resource<RenderDevice>();
      if (!render) {
        return;
      }
      auto& renderer = render->get_renderer();
      const auto resource_stats = render->resources().stats();
      ImGui::Text(
        "GPU Resources: %u meshes, %u textures, %u buffers",
        resource_stats.meshes,
        resource_stats.textures,
        resource_stats.buffers
      );
      if (ImGui::CollapsingHeader("GPU Timings", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (!renderer.gpu_timings_supported()) {
          ImGui::TextUnformatted("GPU timestamps unavailable");
        } else {
          ImGui::Text("Total: %.3f ms", renderer.total_gpu_ms());
          for (const auto& timing : renderer.pass_timings()) {
            auto found = this->timing_ema_.find(timing.name);
            if (found == this->timing_ema_.end()) {
              found = this->timing_ema_.emplace(timing.name, timing.gpu_ms).first;
            } else {
              found->second = glm::mix(found->second, timing.gpu_ms, 0.1f);
            }
            const float total = std::max(renderer.total_gpu_ms(), 0.0001f);
            ImGui::Text("%-24s %7.3f ms", timing.name.c_str(), found->second);
            ImGui::SameLine();
            ImGui::ProgressBar(found->second / total, ImVec2(120.f, 0.f), "");
          }
        }
      }

      if (auto* reload = world.try_resource<ShaderHotReloadStatus>(); reload) {
        if (ImGui::CollapsingHeader("Shaders")) {
          ImGui::Text("Reloads: %u", reload->total_reloads);
          ImGui::Text(
            "Last: %u reloaded / %u failed",
            reload->last_reloaded_count,
            reload->last_failed_count
          );
          if (!reload->last_error.empty()) {
            ImGui::TextWrapped("Error: %s", reload->last_error.c_str());
          }
          if (ImGui::Button("Reload Shaders (F5)")) {
            reload->request_reload = true;
          }
        }
      }
    });

    registry.add_panel("RenderGraph Inspector", 10, false, [this](World& world, DebugUi&) {
      auto* render = world.try_resource<RenderDevice>();
      if (!render) {
        return;
      }
      auto& renderer = render->get_renderer();
      auto& graph = render->graph();
      const auto images = graph.named_images();
      std::vector<const char*> names;
      std::vector<RenderGraph::NamedImageEntry> usable;
      names.reserve(images.size());
      usable.reserve(images.size());
      for (const auto& image : images) {
        if (
          image.id == SWAPCHAIN_ID || graph.image_samples(image.id) != SampleCount::e1
          || !graph.image_extent(image.id).has_value()
        ) {
          continue;
        }
        usable.push_back(image);
        names.push_back(usable.back().name.c_str());
      }
      int selected = -1;
      for (size_t i = 0; i < usable.size(); ++i) {
        if (usable[i].name == this->selected_image_) {
          selected = static_cast<int>(i);
          break;
        }
      }
      if (!names.empty() && ImGui::Combo("Image", &selected, names.data(), int(names.size()))) {
        this->selected_image_ = usable[static_cast<size_t>(selected)].name;
      }
      ImGui::Checkbox("Preview", &this->preview_enabled_);
      auto* preview_pass = graph.find_pass("ui_overlay");
      if (this->preview_enabled_ && !this->selected_image_.empty()) {
        const auto found = std::find_if(
          usable.begin(),
          usable.end(),
          [this](const RenderGraph::NamedImageEntry& entry) {
            return entry.name == this->selected_image_;
          }
        );
        if (found != usable.end()) {
          const auto extent = graph.image_extent(found->id);
          if (extent) {
            if (preview_pass) {
              preview_pass->set_dynamic_read(found->id);
            }
            ImGui::Text("%s  %ux%u", found->name.c_str(), extent->width, extent->height);
            if (auto sampled = renderer.sampled(found->id); sampled) {
              const float scale = std::min(1.f, 320.f / float(std::max(extent->width, 1u)));
              ImGui::Image(
                pack_sampled_image(*sampled),
                ImVec2(float(extent->width) * scale, float(extent->height) * scale)
              );
            }
          }
        } else if (preview_pass) {
          preview_pass->set_dynamic_read(INVALID_IMAGE_ID);
        }
      } else if (preview_pass) {
        preview_pass->set_dynamic_read(INVALID_IMAGE_ID);
      }

      if (ImGui::CollapsingHeader("Passes")) {
        for (const auto& pass : graph.pass_infos()) {
          const char* state = pass.culled ? " [culled]" : (!pass.enabled ? " [disabled]" : "");
          ImGui::Text("%s%s", pass.name.c_str(), state);
        }
      }
      if (ImGui::CollapsingHeader("Diagnostics")) {
        if (graph.diagnostics().empty()) {
          ImGui::TextUnformatted("No skipped optional passes");
        } else {
          for (const auto& message : graph.diagnostics()) {
            ImGui::TextColored(ImVec4(1.f, 0.75f, 0.25f, 1.f), "%s", message.c_str());
          }
        }
      }
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
