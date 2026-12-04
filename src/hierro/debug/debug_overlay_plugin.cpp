#include "hierro/debug/debug_overlay_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/debug/imgui_plugin.hpp"
#include "hierro/scene/cascaded_shadow_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/culling_stats.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/post_process_plugin.hpp"
#include "hierro/scene/taa_plugin.hpp"
#include <imgui.h>

namespace hierro {

std::string_view DebugOverlayPlugin::name() const {
  return "debug_overlay";
}

std::vector<PluginId> DebugOverlayPlugin::requires_plugins() const {
  return { plugin_id<ImGuiPlugin>() };
}

hierro::Status DebugOverlayPlugin::build(App& app) {
  app.add_system(Stage::Update, [this](World& world) -> hierro::Status {
    auto* input = world.try_resource<Input>();
    if (input && input->just_pressed(Key::F1)) {
      this->visible_ = !this->visible_;
    }
    return hierro::Ok();
  });

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* registry = world.try_resource<DebugUiRegistry>();
    if (!registry) {
      return hierro::Ok();
    }
    registry->add_panel("Hierro Debug", [this](World& world) {
      if (!this->visible_) {
        return;
      }
      const float scale = ImGui::GetFontSize() / 13.f;
      ImGui::SetNextWindowSize(ImVec2(340.f * scale, 520.f * scale), ImGuiCond_FirstUseEver);
      if (!ImGui::Begin("Hierro Debug", &this->visible_)) {
        ImGui::End();
        return;
      }

      const auto* time = world.try_resource<Time>();
      const auto* stats = world.try_resource<CullingStats>();
      const auto* camera = world.try_resource<FrameCamera>();
      if (ImGui::CollapsingHeader("Performance & Culling", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (time) {
          const float fps = time->delta_seconds > 0.00001f ? 1.f / time->delta_seconds : 0.f;
          ImGui::Text("FPS: %.1f", fps);
          ImGui::Text("Frame: %.2f ms", time->delta_seconds * 1000.f);
        }
        ImGui::Text(
          "Resolution: %.0f x %.0f",
          ImGui::GetIO().DisplaySize.x,
          ImGui::GetIO().DisplaySize.y
        );
        if (stats) {
          ImGui::Text(
            "Culling: %u total / %u frustum / %u occlusion / %u visible",
            stats->total_draws,
            stats->frustum_culled,
            stats->occlusion_culled,
            stats->visible_draws
          );
        }
      }

      if (camera && ImGui::CollapsingHeader("Camera")) {
        ImGui::Text(
          "Position: %.2f, %.2f, %.2f",
          camera->camera_pos.x,
          camera->camera_pos.y,
          camera->camera_pos.z
        );
      }

      if (ImGui::CollapsingHeader("Lighting & Environment")) {
        auto lights = world.registry().view<DirectionalLight>();
        for (const auto entity : lights) {
          auto& light = lights.get<DirectionalLight>(entity);
          ImGui::DragFloat3("Sun direction", &light.direction.x, 0.01f);
          ImGui::SliderFloat("Sun intensity", &light.intensity, 0.f, 16.f);
          ImGui::ColorEdit3("Sun color", &light.color.x);
          ImGui::Checkbox("Cast shadows", &light.cast_shadows);
          break;
        }
        if (auto* environment = world.try_resource<Environment>(); environment) {
          ImGui::Checkbox("Draw skybox", &environment->draw_skybox);
          ImGui::SliderFloat("IBL intensity", &environment->ibl_intensity, 0.f, 2.f);
        }
      }

      if (
        auto* shadows = world.try_resource<CascadedShadowSettings>();
        shadows && ImGui::CollapsingHeader("Cascaded Shadows")
      ) {
        ImGui::SliderFloat("Split lambda", &shadows->split_lambda, 0.f, 1.f);
        ImGui::SliderFloat("Max distance", &shadows->max_distance, 5.f, 150.f);
        ImGui::SliderFloat("Blend", &shadows->cascade_blend, 0.f, 0.3f);
        ImGui::Checkbox("Debug cascades", &shadows->debug_cascades);
      }

      if (
        auto* taa = world.try_resource<TaaSettings>();
        taa && ImGui::CollapsingHeader("Anti-Aliasing (TAA)")
      ) {
        ImGui::Checkbox("Enabled", &taa->enabled);
        ImGui::SliderFloat("Blend", &taa->blend_factor, 0.01f, 1.f);
      }

      if (
        auto* post = world.try_resource<PostProcessSettings>();
        post && ImGui::CollapsingHeader("Post-Processing")
      ) {
        ImGui::SliderFloat("Exposure", &post->exposure, 0.1f, 4.f);
        ImGui::Checkbox("Bloom enabled", &post->bloom_enabled);
        ImGui::SliderFloat("Bloom threshold", &post->bloom_threshold, 0.f, 4.f);
        ImGui::SliderFloat("Bloom soft knee", &post->bloom_soft_knee, 0.f, 1.f);
        ImGui::SliderFloat("Bloom intensity", &post->bloom_intensity, 0.f, 1.f);
      }
      ImGui::End();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
