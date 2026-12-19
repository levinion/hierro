#include "hierro/scene/rt/ray_trace_pbr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/scene_markers.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) RayTraceUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 camera_params { 0.1f, 100.f, 1.f, 1.f };
    glm::vec4 sun_direction { 0.f, 1.f, 0.f, 0.02f };
    glm::vec4 sun_color { 0.f };
    glm::vec4 background_color { 0.08f, 0.10f, 0.14f, 1.f };
    glm::vec4 params { 2.f, 1.f, 1.f, 0.f };
    glm::vec4 params1 { 0.f, 800.f, 600.f, 0.f };
    uint32_t env_cubemap_tex = UINT32_MAX;
    uint32_t env_cubemap_sampler = UINT32_MAX;
    float env_max_mip = 0.f;
    float env_intensity = 1.f;
    glm::vec4 env_rotation { 1.f, 0.f, 0.f, 0.f };
    std::array<LocalLightData, FrameLights::kMaxLocalLights> local_lights {};
  };

  static_assert(sizeof(RayTraceUbo) == 16656);
  static_assert(offsetof(RayTraceUbo, local_lights) == 272);

  struct RayTracePush {
    GpuAddress instances = 0;
    GpuAddress tlas_nodes = 0;
    GpuAddress tlas_instance_indices = 0;
    uint32_t tlas_descriptor = UINT32_MAX;
    uint32_t instance_count = 0;
    uint32_t total_triangles = 0;
    uint32_t history_tex = UINT32_MAX;
    uint32_t history_samp = UINT32_MAX;
    uint32_t output_image = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(RayTracePush) == 56);

  uint64_t hash_bytes(uint64_t hash, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
      hash ^= bytes[i];
      hash *= 1099511628211ull;
    }
    return hash;
  }

  template<typename T>
  uint64_t hash_value(uint64_t hash, const T& value) {
    return hash_bytes(hash, &value, sizeof(value));
  }

  uint64_t camera_signature(const FrameCamera& camera, uint32_t width, uint32_t height) {
    uint64_t hash = 1469598103934665603ull;
    hash = hash_bytes(hash, &camera.view, sizeof(camera.view));
    hash = hash_bytes(hash, &camera.proj, sizeof(camera.proj));
    hash = hash_value(hash, width);
    hash = hash_value(hash, height);
    return hash;
  }

  uint64_t lighting_signature(
    const FrameLights& lights,
    const Environment& environment,
    const FrameEnvironmentMap& environment_map
  ) {
    uint64_t hash = 1469598103934665603ull;
    hash = hash_value(hash, lights.directional_dir);
    hash = hash_value(hash, lights.directional_color);
    hash = hash_value(hash, lights.directional_intensity);
    hash = hash_value(hash, environment.ambient_color);
    hash = hash_value(hash, environment.ambient_intensity);
    hash = hash_value(hash, environment.background_color);
    hash = hash_value(hash, environment_map.valid);
    hash = hash_value(hash, environment_map.cubemap.texture);
    hash = hash_value(hash, environment_map.cubemap.sampler);
    hash = hash_value(hash, environment_map.intensity);
    hash = hash_value(hash, environment_map.rotation);
    return hash;
  }

  glm::vec4 normalized_direction(const glm::vec3& direction) {
    const float length_sq = glm::dot(direction, direction);
    const glm::vec3 value =
      length_sq > 1e-6f ? glm::normalize(direction) : glm::vec3(0.f, -1.f, 0.f);
    return glm::vec4(value, 0.f);
  }
} // namespace

struct RayTracePbrPlugin::State {
  uint32_t accum_frames = 1;
  bool accumulation_valid = false;
  uint64_t camera_signature = 0;
  uint64_t lighting_signature = 0;
  uint64_t scene_signature = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t frame_index = 0;
  ImageId accum {};
  ImageId output {};
};

RayTracePbrPlugin::RayTracePbrPlugin(RayTracePbrConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

RayTracePbrPlugin::~RayTracePbrPlugin() = default;

std::string_view RayTracePbrPlugin::name() const {
  return "raytrace_pbr";
}

std::vector<PluginId> RayTracePbrPlugin::requires_plugins() const {
  return {
    plugin_id<RenderPlugin>(),
    plugin_id<ScenePlugin>(),
    plugin_id<RayTracingScenePlugin>(),
  };
}

hierro::Status RayTracePbrPlugin::build(App& app) {
  if (app.world().has_resource<MainRendererPluginMarker>()) {
    return hierro::InvalidArgument("a main renderer plugin is already registered");
  }
  app.world().ensure_resource<MainRendererPluginMarker>();
  app.world().ensure_resource<RayTraceSettings>();
  app.world().ensure_resource<RayTraceStats>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Ray Tracing", 170, false, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<RayTraceSettings>();
      if (!settings) {
        return;
      }
      std::array<std::string_view, 3> presets { "Draft", "Balanced", "Quality" };
      int preset = static_cast<int>(settings->preset);
      if (ui.combo("Preset", preset, presets)) {
        apply_preset(*settings, static_cast<RayTracePreset>(preset));
      }
      std::array<std::string_view, 3> backends { "Auto", "Hardware", "Software" };
      int backend = static_cast<int>(settings->requested_backend);
      if (ui.combo("Backend", backend, backends)) {
        settings->requested_backend = static_cast<RayTraceBackend>(backend);
      }
      int bounces = static_cast<int>(settings->max_bounces);
      if (ui.slider_int("Max bounces", bounces, 1, 4)) {
        settings->max_bounces = static_cast<uint32_t>(bounces);
      }
      int samples = static_cast<int>(settings->samples_per_pixel);
      if (ui.slider_int("Samples / pixel", samples, 1, 4)) {
        settings->samples_per_pixel = static_cast<uint32_t>(samples);
      }
      ui.checkbox("Accumulation", settings->enable_accumulation);
      if (ui.button("Reset accumulation")) {
        settings->reset_accumulation = true;
      }
      if (const auto* stats = w.try_resource<RayTraceStats>(); stats) {
        ui.text(
          stats->active_backend == RayTraceBackend::Hardware ? "Backend: Hardware"
                                                             : "Backend: Software"
        );
        ui.text(
          "Instances: " + std::to_string(stats->instance_count)
          + "  Accum: " + std::to_string(stats->accum_frames)
        );
      }
    });
  });

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& renderer = render->get_renderer();
    auto& targets = world.ensure_resource<SceneTargets>();

    const auto accum = graph.add_storage_target(this->config_.hdr_format);
    const auto output = graph.add_storage_target(this->config_.hdr_format);
    graph.export_image(accum);
    targets.base_hdr_color = output;
    targets.hdr_color = output;
    auto& outputs = world.ensure_resource<RenderOutputs>();
    outputs.scene_color = output;
    this->state_->accum = accum;
    this->state_->output = output;

    const bool hardware = renderer.ray_query_enabled();
    const bool hardware_shader = hardware && std::filesystem::exists(this->config_.hw_shader_path);

    auto* world_ptr = &world;
    auto& pass = graph.add_pass("raytrace_pbr");
    pass.set_phase(render_phases::kMainOpaque);
    targets.main_pass = pass.id();
    pass.read(accum);
    pass.write(output);
    HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline(this->config_.sw_shader_path, "compMain"));
    Pipeline* hardware_pipeline = nullptr;
    if (hardware_shader) {
      auto created = pass.create_compute_pipeline(this->config_.hw_shader_path, "compMain");
      if (created) {
        hardware_pipeline = *created;
      }
    }
    pass.on_execute(
      [this, world_ptr, accum, output, hardware_pipeline](RenderContext& ctx) -> hierro::Status {
        const auto& camera = world_ptr->resource<FrameCamera>();
        const auto& lights = world_ptr->resource<FrameLights>();
        const auto& environment = world_ptr->resource<Environment>();
        const auto& environment_map = world_ptr->resource<FrameEnvironmentMap>();
        auto& settings = world_ptr->resource<RayTraceSettings>();
        auto& data = world_ptr->ensure_resource<SceneRayTracingData>();
        auto& stats = world_ptr->ensure_resource<RayTraceStats>();
        const auto extent = ctx.extent();
        const uint32_t width = std::max(extent.width, 1u);
        const uint32_t height = std::max(extent.height, 1u);
        const uint64_t next_camera = camera_signature(camera, width, height);
        const uint64_t next_lighting = lighting_signature(lights, environment, environment_map);
        uint64_t next_scene = hash_value(
          hash_value(1469598103934665603ull, data.instances_buffer),
          data.instance_count
        );
        next_scene = hash_value(next_scene, data.active_backend);
        next_scene = hash_value(next_scene, settings.samples_per_pixel);
        next_scene = hash_value(next_scene, settings.max_bounces);

        const bool reset = settings.reset_accumulation || !settings.enable_accumulation
          || !this->state_->accumulation_valid || next_camera != this->state_->camera_signature
          || next_lighting != this->state_->lighting_signature
          || next_scene != this->state_->scene_signature;
        if (reset) {
          this->state_->accum_frames = 1;
        } else {
          this->state_->accum_frames = std::min(this->state_->accum_frames + 1u, 4096u);
        }
        this->state_->camera_signature = next_camera;
        this->state_->lighting_signature = next_lighting;
        this->state_->scene_signature = next_scene;
        this->state_->width = width;
        this->state_->height = height;
        this->state_->accumulation_valid = true;
        if (settings.reset_accumulation) {
          settings.reset_accumulation = false;
        }

        stats.active_backend = data.active_backend;
        if (data.active_backend == RayTraceBackend::Hardware && hardware_pipeline) {
          HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(hardware_pipeline));
        }
        stats.accum_frames = this->state_->accum_frames;
        stats.instance_count = data.instance_count;
        stats.total_triangles = data.total_triangles;

        const glm::vec3 sun_dir = -glm::vec3(normalized_direction(lights.directional_dir));
        RayTraceUbo ubo;
        ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
        ubo.view = camera.view;
        ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
        ubo.camera_params = glm::vec4(
          camera.near_plane,
          camera.far_plane,
          camera.aspect_ratio,
          std::tan(glm::radians(camera.fov_y_deg) * 0.5f)
        );
        ubo.sun_direction = glm::vec4(sun_dir, settings.sun_angular_radius);
        ubo.sun_color = glm::vec4(lights.directional_color * lights.directional_intensity, 1.f);
        ubo.background_color = glm::vec4(environment.background_color, 1.f);
        if (environment_map.valid) {
          ubo.env_cubemap_tex = environment_map.cubemap.texture;
          ubo.env_cubemap_sampler = environment_map.cubemap.sampler;
          ubo.env_max_mip = environment_map.max_mip;
          ubo.env_intensity = environment_map.intensity;
          ubo.env_rotation = environment_map.rotation;
        }
        ubo.params = glm::vec4(
          float(std::clamp(settings.max_bounces, 1u, 4u)),
          float(std::clamp(settings.samples_per_pixel, 1u, 4u)),
          float(this->state_->accum_frames),
          this->state_->accum_frames > 1 ? 1.f : 0.f
        );
        const uint32_t local_count =
          std::min<uint32_t>(lights.local_lights.size(), FrameLights::kMaxLocalLights);
        ubo.params1 = glm::vec4(
          float(this->state_->frame_index),
          float(width),
          float(height),
          float(local_count)
        );
        for (uint32_t i = 0; i < local_count; ++i) {
          ubo.local_lights[i] = lights.local_lights[i];
        }
        HIERRO_ASSIGN_OR_RETURN(auto history, ctx.sampled(accum));
        HIERRO_ASSIGN_OR_RETURN(uint32_t output_image, ctx.storage(output));
        HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          RayTracePush {
            data.instances_buffer,
            data.tlas_nodes,
            data.tlas_instance_indices,
            data.tlas_descriptor,
            data.instance_count,
            data.total_triangles,
            history.image,
            history.sampler,
            output_image,
            ubo_address,
          }
        );
        HIERRO_RETURN_IF_ERROR(ctx.dispatch_2d(width, height, 8, 8));
        ++this->state_->frame_index;
        return hierro::Ok();
      }
    );

    auto& accum_copy = graph.add_copy_pass("raytrace_accum_copy", output, accum);
    accum_copy.set_phase(render_phases::kMainOpaque);
    targets.main_phase2_pass = accum_copy.id();
    return hierro::Ok();
  }).in_set<render_startup_sets::MainRenderer>();
  return hierro::Ok();
}

} // namespace hierro
