#include "hierro/scene/pbr/cluster_light.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/render/rhi/buffer.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <glm/glm.hpp>
#include <memory>
#include <utility>

namespace hierro {
namespace {
  constexpr uint32_t kLightBufferCount = 3;
  constexpr uint64_t kLightBytes = uint64_t(FrameLights::kMaxLocalLights) * sizeof(LocalLightData);
  constexpr uint64_t kGridBytes = uint64_t(FrameClusteredLights::kGridX)
    * FrameClusteredLights::kGridY * FrameClusteredLights::kGridZ * 2u * sizeof(uint32_t);
  constexpr uint64_t kIndexBytes = uint64_t(FrameClusteredLights::kGridX)
    * FrameClusteredLights::kGridY * FrameClusteredLights::kGridZ
    * FrameClusteredLights::kMaxLightsPerCluster * sizeof(uint32_t);

  struct alignas(16) ClusterComputeUbo {
    glm::mat4 inv_proj { 1.f };
    glm::mat4 view { 1.f };
    float z_scale = 1.f;
    float z_bias = 0.f;
    uint32_t light_count = 0;
    uint32_t pad0 = 0;
  };

  static_assert(sizeof(ClusterComputeUbo) == 144);

  struct ClusterComputePush {
    GpuAddress lights = 0;
    GpuAddress cluster_grid = 0;
    GpuAddress light_indices = 0;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(ClusterComputePush) == 32);

  void draw_clustered_light_debug_panel(World& w, DebugUi& ui) {
    auto* settings = w.try_resource<ClusteredLightSettings>();
    if (!settings) {
      return;
    }
    ui.checkbox("Enabled", settings->enabled);
    if (const auto* lights = w.try_resource<FrameLights>(); lights) {
      ui.text("Local lights: " + std::to_string(lights->local_lights.size()));
    }
    if (const auto* clustered = w.try_resource<FrameClusteredLights>(); clustered) {
      ui.text(clustered->valid ? "Clustered culling: enabled" : "Clustered culling: disabled");
    }
  }

  void register_clustered_light_debug_panel(World& world) {
    register_debug_panel_if_present(
      world,
      "Clustered Lights",
      126,
      false,
      [](World& w, DebugUi& ui) { draw_clustered_light_debug_panel(w, ui); }
    );
  }
} // namespace

struct ClusteredLightPlugin::State {
  std::array<Buffer*, kLightBufferCount> lights {};
  Buffer* cluster_grid = nullptr;
  Buffer* light_indices = nullptr;
  std::array<BufferId, kLightBufferCount> light_ids {};
  BufferId grid_id {};
  BufferId index_id {};
  uint32_t frame_slot = 0;

  hierro::Status setup(World& world, RenderDevice& render);
  hierro::Status render(RenderContext& ctx, World& world);
};

ClusteredLightPlugin::ClusteredLightPlugin() = default;

ClusteredLightPlugin::~ClusteredLightPlugin() = default;

std::string_view ClusteredLightPlugin::name() const {
  return "clustered_light";
}

std::vector<PluginId> ClusteredLightPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status ClusteredLightPlugin::State::setup(World& world, RenderDevice& render) {
  auto& graph = render.graph();
  auto& resources = render.resources();
  auto& clustered_targets = world.ensure_resource<ClusteredLightTargets>();
  clustered_targets.light_buffers.clear();
  const BufferDesc light_desc {
    .size = kLightBytes,
    .usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress,
    .host_visible = true,
  };
  for (uint32_t i = 0; i < kLightBufferCount; ++i) {
    const auto name = "scene.cluster_lights." + std::to_string(i);
    HIERRO_ASSIGN_OR_RETURN(auto handle, resources.create_buffer(name, light_desc));
    this->lights[i] = resources.get(handle);
    if (!this->lights[i]) {
      return hierro::Internal("clustered light buffer creation returned a null buffer");
    }
    this->light_ids[i] = graph.add_buffer(name, *this->lights[i]);
    clustered_targets.light_buffers.push_back(this->light_ids[i]);
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto grid_handle,
    resources.create_buffer(
      "scene.cluster_grid",
      BufferDesc {
        .size = kGridBytes,
        .usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress,
        .host_visible = false,
      }
    )
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto index_handle,
    resources.create_buffer(
      "scene.cluster_indices",
      BufferDesc {
        .size = kIndexBytes,
        .usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress,
        .host_visible = false,
      }
    )
  );
  this->cluster_grid = resources.get(grid_handle);
  this->light_indices = resources.get(index_handle);
  if (!this->cluster_grid || !this->light_indices) {
    return hierro::Internal("clustered light output buffer creation returned a null buffer");
  }
  this->grid_id = graph.add_buffer("scene.cluster_grid", *this->cluster_grid);
  this->index_id = graph.add_buffer("scene.cluster_indices", *this->light_indices);
  clustered_targets.grid = this->grid_id;
  clustered_targets.indices = this->index_id;

  world.insert_resource<FrameClusteredLights>(FrameClusteredLights {});

  auto& pass = graph.add_pass("clustered_light_cull");
  pass.set_phase(render_phases::kPrepare);
  for (const auto id : this->light_ids) {
    pass.read_buffer(id);
  }
  pass.write_buffer(this->grid_id, this->index_id);
  HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/hierro_scene_cluster_cull.spv"));

  auto* world_ptr = &world;
  pass.on_execute([this, world_ptr](RenderContext& ctx) -> hierro::Status {
    return this->render(ctx, *world_ptr);
  });
  return hierro::Ok();
}

hierro::Status ClusteredLightPlugin::State::render(RenderContext& ctx, World& world) {
  auto* cluster_data = world.try_resource<FrameClusteredLights>();
  const auto* settings = world.try_resource<ClusteredLightSettings>();
  if (!cluster_data) {
    return hierro::Ok();
  }
  if (settings && !settings->enabled) {
    cluster_data->valid = false;
    return hierro::Ok();
  }
  auto* camera = world.try_resource<FrameCamera>();
  auto* lights = world.try_resource<FrameLights>();
  if (!camera || !lights || !camera->valid) {
    cluster_data->valid = false;
    return hierro::Ok();
  }
  const uint32_t count = static_cast<uint32_t>(
    std::min<size_t>(lights->local_lights.size(), FrameLights::kMaxLocalLights)
  );
  if (count == 0u) {
    cluster_data->light_count = 0u;
    cluster_data->valid = false;
    return hierro::Ok();
  }
  const uint32_t slot = this->frame_slot++ % kLightBufferCount;
  std::array<LocalLightData, FrameLights::kMaxLocalLights> packed {};
  for (uint32_t i = 0; i < count; ++i) {
    packed[i] = lights->local_lights[i];
  }
  HIERRO_RETURN_IF_ERROR(this->lights[slot]->write(packed.data(), kLightBytes));

  const float near_plane = std::max(camera->near_plane, 1e-4f);
  const float far_plane = std::max(camera->far_plane, near_plane + 1e-3f);
  const float z_scale = float(FrameClusteredLights::kGridZ) / std::log(far_plane / near_plane);
  const float z_bias = -z_scale * std::log(near_plane);

  ClusterComputeUbo ubo;
  ubo.inv_proj = glm::inverse(camera->proj);
  ubo.view = camera->view;
  ubo.z_scale = z_scale;
  ubo.z_bias = z_bias;
  ubo.light_count = count;
  HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));

  cluster_data->lights_buffer = this->lights[slot]->address();
  cluster_data->cluster_grid = this->cluster_grid->address();
  cluster_data->light_indices = this->light_indices->address();
  cluster_data->light_count = count;
  cluster_data->z_scale = z_scale;
  cluster_data->z_bias = z_bias;
  cluster_data->valid = true;

  ctx.push_data(
    ClusterComputePush {
      cluster_data->lights_buffer,
      cluster_data->cluster_grid,
      cluster_data->light_indices,
      ubo_address,
    }
  );
  ctx.dispatch(
    (FrameClusteredLights::kGridX + 3u) / 4u,
    (FrameClusteredLights::kGridY + 3u) / 4u,
    FrameClusteredLights::kGridZ
  );
  return hierro::Ok();
}

hierro::Status ClusteredLightPlugin::build(App& app) {
  app.world().ensure_resource<ClusteredLightSettings>();
  app.add_system(Stage::Startup, [](World& world) { register_clustered_light_debug_panel(world); });
  app
    .add_system(
      Stage::Startup,
      [this](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        this->state_ = std::make_unique<State>();
        return this->state_->setup(world, *render);
      }
    )
    .in_set<render_startup_sets::Prepare>();
  return hierro::Ok();
}

} // namespace hierro
