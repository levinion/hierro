#include "hierro/debug/debug_overlay_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/debug/imgui_plugin.hpp"
#include "hierro/scene/pbr/cascaded_shadow_plugin.hpp"
#include "hierro/scene/pbr/clustered_light_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/scene/rt/ray_trace_pbr_plugin.hpp"
#include "hierro/scene/rt/ssr_rt_fallback_plugin.hpp"
#include "hierro/scene/rt/ssgi_rt_fallback_plugin.hpp"
#include "hierro/scene/async_asset_plugin.hpp"
#include "hierro/render/shader_hot_reload_plugin.hpp"
#include "hierro/scene/post/taa_plugin.hpp"
#include <algorithm>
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
      ImGui::SetNextWindowSize(ImVec2(340.f * scale, 420.f * scale), ImGuiCond_FirstUseEver);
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
        if (const auto* info = world.try_resource<OcclusionCullingInfo>(); info) {
          const char* mode = info->two_phase_hiz ? "Two-Phase Hi-Z"
            : info->hardware_query               ? "Hardware Query"
                                                 : "Off";
          ImGui::Text("Occlusion mode: %s", mode);
        } else {
          ImGui::TextUnformatted("Occlusion mode: Off");
        }
        if (stats) {
          ImGui::Text(
            "Culling: %u total / %u frustum / %u occlusion / %u visible",
            stats->total_draws,
            stats->frustum_culled,
            stats->occlusion_culled,
            stats->visible_draws
          );
          ImGui::Text("Occlusion Culled: %u", stats->occlusion_culled);
        }
      }

      if (auto* render = world.try_resource<RenderDevice>(); render) {
        auto& renderer = render->get_renderer();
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
              const float ema = found->second;
              const float total = std::max(renderer.total_gpu_ms(), 0.0001f);
              ImGui::Text("%-24s %7.3f ms", timing.name.c_str(), ema);
              ImGui::SameLine();
              ImGui::ProgressBar(ema / total, ImVec2(120.f, 0.f), "");
            }
          }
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
        if (const auto* lights = world.try_resource<FrameLights>(); lights) {
          ImGui::Text("Local lights: %zu (Point + Spot)", lights->local_lights.size());
        }
        if (const auto* clustered = world.try_resource<FrameClusteredLights>(); clustered) {
          ImGui::Text("Clustered culling: %s (16x9x24)", clustered->valid ? "enabled" : "pending");
        } else {
          ImGui::TextUnformatted("Clustered culling: disabled");
        }
      }

      if (
        (world.try_resource<AsyncAssetLoader>() != nullptr
         || world.try_resource<ShaderHotReloadStatus>() != nullptr)
        && ImGui::CollapsingHeader("Assets & Shaders")
      ) {
        if (const auto* loader = world.try_resource<AsyncAssetLoader>(); loader) {
          const auto state = loader->state();
          const auto filename = loader->active_path().filename().string();
          if (state == AssetLoadState::Loading) {
            ImGui::Text("Loading %s...", filename.c_str());
          } else if (state == AssetLoadState::Ready) {
            ImGui::Text("Ready (%.1f ms)", loader->last_load_ms());
          } else if (state == AssetLoadState::Failed) {
            ImGui::Text("Failed: %s", loader->last_error().c_str());
          } else {
            ImGui::TextUnformatted("Idle");
          }
          if (loader->pending_count() > 1) {
            ImGui::Text("Pending requests: %u", loader->pending_count());
          }
        }
        if (auto* reload = world.try_resource<ShaderHotReloadStatus>(); reload) {
          ImGui::Text("Shader reloads: %u", reload->total_reloads);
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

      if (
        auto* rt = world.try_resource<RayTraceSettings>();
        rt && ImGui::CollapsingHeader("Ray Tracing")
      ) {
        if (auto* data = world.try_resource<SceneRayTracingData>(); data) {
          const char* backend = data->active_backend == RayTraceBackend::Hardware
            ? "Hardware RayQuery"
            : "Software BVH2";
          ImGui::Text("Backend: %s", backend);
          ImGui::Text("Instances: %u", data->instance_count);
          ImGui::Text("Triangles: %u", data->total_triangles);
        }
        if (auto* stats = world.try_resource<RayTraceStats>(); stats) {
          ImGui::Text("Accumulated frames: %u", stats->accum_frames);
        }
        int bounces = static_cast<int>(rt->max_bounces);
        if (ImGui::SliderInt("Max Bounces", &bounces, 1, 4)) {
          rt->max_bounces = static_cast<uint32_t>(bounces);
        }
        int spp = static_cast<int>(rt->samples_per_pixel);
        if (ImGui::SliderInt("Samples per pixel", &spp, 1, 4)) {
          rt->samples_per_pixel = static_cast<uint32_t>(spp);
        }
        ImGui::SliderFloat("Sun softness", &rt->sun_angular_radius, 0.f, 0.2f);
        ImGui::Checkbox("Enable accumulation", &rt->enable_accumulation);
        if (ImGui::Button("Reset accumulation")) {
          rt->reset_accumulation = true;
        }
      }

      if (auto* ssr = world.try_resource<SsrSettings>(); ssr && ImGui::CollapsingHeader("SSR")) {
        ImGui::PushID("ssr");
        if (auto* fallback = world.try_resource<SsrRtFallbackSettings>(); fallback) {
          ImGui::Checkbox("RT Fallback enabled", &fallback->enabled);
        }
        ImGui::Checkbox("Enabled", &ssr->enabled);
        ImGui::SliderFloat("Intensity", &ssr->intensity, 0.f, 2.f);
        ImGui::SliderFloat("Max roughness", &ssr->max_roughness, 0.f, 1.f);
        ImGui::SliderFloat("Max distance", &ssr->max_distance, 1.f, 100.f);
        ImGui::SliderFloat("Thickness", &ssr->thickness, 0.01f, 1.f);
        int steps = static_cast<int>(ssr->max_steps);
        if (ImGui::SliderInt("Max steps", &steps, 8, 48)) {
          ssr->max_steps = static_cast<uint32_t>(steps);
        }
        ImGui::SliderFloat("Temporal blend", &ssr->temporal_blend, 0.f, 1.f);
        ImGui::Checkbox("Debug only", &ssr->debug_only);
        if (auto* fallback = world.try_resource<SsrRtFallbackSettings>(); fallback) {
          const auto* data = world.try_resource<SceneRayTracingData>();
          const char* backend = data && data->active_backend == RayTraceBackend::Hardware
            ? "Hardware RayQuery"
            : "Software BVH2";
          ImGui::Separator();
          ImGui::Text("RT Fallback backend: %s", backend);
          ImGui::Checkbox("RT Shadows", &fallback->trace_shadows);
          ImGui::SliderFloat("RT Max distance", &fallback->max_distance, 1.f, 150.f);
          ImGui::Checkbox("RT Debug mask", &fallback->debug_mask);
        }
        ImGui::PopID();
      }

      if (
        auto* ssgi = world.try_resource<SsgiSettings>(); ssgi && ImGui::CollapsingHeader("SSGI")
      ) {
        ImGui::PushID("ssgi");
        if (auto* fallback = world.try_resource<SsgiRtFallbackSettings>(); fallback) {
          ImGui::Checkbox("RT Fallback enabled", &fallback->enabled);
        }
        ImGui::Checkbox("Enabled", &ssgi->enabled);
        ImGui::SliderFloat("Intensity", &ssgi->intensity, 0.f, 2.f);
        ImGui::SliderFloat("Max distance", &ssgi->max_distance, 1.f, 100.f);
        ImGui::SliderFloat("Thickness", &ssgi->thickness, 0.01f, 1.f);
        int steps = static_cast<int>(ssgi->max_steps);
        if (ImGui::SliderInt("Max steps", &steps, 8, 48)) {
          ssgi->max_steps = static_cast<uint32_t>(steps);
        }
        ImGui::SliderFloat("Temporal blend", &ssgi->temporal_blend, 0.f, 1.f);
        ImGui::Checkbox("Debug only", &ssgi->debug_only);
        if (auto* fallback = world.try_resource<SsgiRtFallbackSettings>(); fallback) {
          const auto* data = world.try_resource<SceneRayTracingData>();
          const char* backend = data && data->active_backend == RayTraceBackend::Hardware
            ? "Hardware RayQuery"
            : "Software BVH2";
          ImGui::Separator();
          ImGui::Text("RT Fallback backend: %s", backend);
          ImGui::Checkbox("RT Shadows", &fallback->trace_shadows);
          ImGui::SliderFloat("RT Max distance", &fallback->max_distance, 1.f, 150.f);
          ImGui::Checkbox("RT Debug mask", &fallback->debug_mask);
        }
        ImGui::PopID();
      }
      ImGui::End();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
