#include "hierro/scene/culling/hiz_culling_plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/buffer.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/post/hiz_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <glm/glm.hpp>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  constexpr uint32_t kHiZLevels = 6;
  constexpr uint32_t kCullLocalSize = 64;
  constexpr uint32_t kDrawCommandBytes = sizeof(DrawIndirectCommand);

  struct alignas(16) HiZObjectGpu {
    glm::vec4 aabb_min { 0.f };
    glm::vec4 aabb_max { 0.f };
    uint32_t index_count = 0;
    uint32_t flags = 0; // bit 0: conservative bounds are valid
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
  };

  static_assert(sizeof(HiZObjectGpu) == 48);

  struct alignas(16) HiZCullUbo {
    glm::mat4 view_proj { 1.f };
    glm::vec4 screen { 1.f, 1.f, 1.f, 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::uvec4 params { 0u }; // object_count, history_valid, phase, 0
  };

  static_assert(sizeof(HiZCullUbo) == 112);

  struct HiZCullPush {
    GpuAddress objects = 0;
    GpuAddress commands = 0;
    GpuAddress visible = 0;
    GpuAddress stats = 0;
    GpuAddress ubo = 0;
    uint32_t hiz_tex[kHiZLevels] {};
    uint32_t hiz_samp[kHiZLevels] {};
  };

  static_assert(sizeof(HiZCullPush) == 88);

} // namespace

struct HiZCullingPlugin::State {
  std::unique_ptr<Buffer> objects;
  std::unique_ptr<Buffer> phase1_commands;
  std::unique_ptr<Buffer> phase2_commands;
  std::unique_ptr<Buffer> phase1_visible;
  std::unique_ptr<Buffer> stats;
  BufferId objects_id = INVALID_BUFFER_ID;
  BufferId phase1_id = INVALID_BUFFER_ID;
  BufferId phase2_id = INVALID_BUFFER_ID;
  BufferId visible_id = INVALID_BUFFER_ID;
  BufferId stats_id = INVALID_BUFFER_ID;
  std::array<ImageId, kHiZLevels> hiz {
    INVALID_IMAGE_ID, INVALID_IMAGE_ID, INVALID_IMAGE_ID,
    INVALID_IMAGE_ID, INVALID_IMAGE_ID, INVALID_IMAGE_ID,
  };
  std::array<ImageId, kHiZLevels> hiz_prev {
    INVALID_IMAGE_ID, INVALID_IMAGE_ID, INVALID_IMAGE_ID,
    INVALID_IMAGE_ID, INVALID_IMAGE_ID, INVALID_IMAGE_ID,
  };
  std::vector<HiZObjectGpu> packed_objects;
  std::vector<uint8_t> visible_mask;
  glm::mat4 prev_view_proj { 1.f };
  uint32_t prev_width = 0;
  uint32_t prev_height = 0;
  uint32_t max_draws = 0;
  uint32_t object_count = 0;
  bool history_valid = false;
  bool available = false;
};

HiZCullingPlugin::HiZCullingPlugin(HiZCullingConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

HiZCullingPlugin::~HiZCullingPlugin() = default;

std::string_view HiZCullingPlugin::name() const {
  return "hiz_culling";
}

std::vector<PluginId> HiZCullingPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>(), plugin_id<HiZPlugin>() };
}

std::vector<PluginId> HiZCullingPlugin::after_plugins() const {
  return { plugin_id<FrustumCullingPlugin>() };
}

hierro::Status HiZCullingPlugin::build(App& app) {
  if (app.world().has_resource<OcclusionCullingPluginMarker>()) {
    return hierro::InvalidArgument("an occlusion culling plugin is already registered");
  }
  app.world().ensure_resource<OcclusionCullingPluginMarker>();
  app.world().ensure_resource<CullingStats>();
  app.world().ensure_resource<HiZCullingSettings>();
  app.world().ensure_resource<OcclusionCullingInfo>().two_phase_hiz = true;
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Hi-Z Culling", 122, false, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<HiZCullingSettings>();
      if (!settings) {
        return;
      }
      ui.checkbox("Enabled", settings->enabled);
      if (const auto* stats = w.try_resource<CullingStats>(); stats) {
        ui.text(
          "Total: " + std::to_string(stats->total_draws)
          + "  Visible: " + std::to_string(stats->visible_draws)
        );
        ui.text("Occlusion culled: " + std::to_string(stats->occlusion_culled));
      }
    });
  });

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    this->state_ = std::make_unique<State>();
    auto& graph = render->graph();
    auto& renderer = render->get_renderer();
    const auto depth = graph.find_image(this->config_.depth_input_name);
    if (!depth || graph.find_image(std::string(graph_slots::kMsaaColor)).has_value()) {
      graph.add_diagnostic(
        !depth ? "hiz_culling skipped: missing " + std::string(graph_slots::kMainDepth)
               : "hiz_culling skipped: MSAA is enabled"
      );
      this->state_->available = false;
      world.ensure_resource<GpuIndirectDraws>().active = false;
      return hierro::Ok();
    }
    for (uint32_t i = 0; i < kHiZLevels; ++i) {
      const auto hiz = graph.find_image(std::string(graph_slots::kHiZPrefix) + std::to_string(i));
      if (!hiz) {
        graph.add_diagnostic(
          "hiz_culling skipped: missing " + std::string(graph_slots::kHiZPrefix) + std::to_string(i)
        );
        this->state_->available = false;
        world.ensure_resource<GpuIndirectDraws>().active = false;
        return hierro::Ok();
      }
      this->state_->hiz[i] = *hiz;
    }

    this->state_->max_draws = std::max(this->config_.max_draws, 1u);
    const uint64_t object_bytes = uint64_t(this->state_->max_draws) * sizeof(HiZObjectGpu);
    const uint64_t command_bytes = uint64_t(this->state_->max_draws) * kDrawCommandBytes;
    const uint64_t visible_bytes = uint64_t(this->state_->max_draws) * sizeof(uint32_t);

    HIERRO_ASSIGN_OR_RETURN(
      this->state_->objects,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = object_bytes,
          .usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress,
          .host_visible = true,
        }
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      this->state_->phase1_commands,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = command_bytes,
          .usage = BufferUsage::eStorage | BufferUsage::eIndirect | BufferUsage::eDeviceAddress,
          .host_visible = false,
        }
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      this->state_->phase2_commands,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = command_bytes,
          .usage = BufferUsage::eStorage | BufferUsage::eIndirect | BufferUsage::eDeviceAddress,
          .host_visible = false,
        }
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      this->state_->phase1_visible,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = visible_bytes,
          .usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress,
          .host_visible = false,
        }
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      this->state_->stats,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = 4 * sizeof(uint32_t),
          .usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress,
          .host_visible = true,
          .host_random_access = true,
        }
      )
    );

    const auto register_buffer = [&](std::string_view name, Buffer& buffer) {
      const auto id = graph.add_buffer(name, buffer);
      graph.bind_buffer(name, id);
      return id;
    };
    this->state_->objects_id = register_buffer("scene.hiz.objects", *this->state_->objects);
    this->state_->phase1_id =
      register_buffer("scene.hiz.phase1_commands", *this->state_->phase1_commands);
    this->state_->phase2_id =
      register_buffer("scene.hiz.phase2_commands", *this->state_->phase2_commands);
    this->state_->visible_id =
      register_buffer("scene.hiz.phase1_visible", *this->state_->phase1_visible);
    this->state_->stats_id = register_buffer("scene.hiz.stats", *this->state_->stats);

    for (uint32_t i = 0; i < kHiZLevels; ++i) {
      this->state_->hiz_prev[i] = graph.add_color_target_scaled(Format::eR32G32Sfloat, 2u << i);
      graph.bind_image("scene.hiz.prev." + std::to_string(i), this->state_->hiz_prev[i]);
      graph.export_image(this->state_->hiz_prev[i]);
    }
    graph.export_buffer(this->state_->stats_id);

    auto& indirect = world.ensure_resource<GpuIndirectDraws>();
    indirect.phase1_commands = this->state_->phase1_commands.get();
    indirect.phase2_commands = this->state_->phase2_commands.get();
    indirect.phase1_buffer_id = this->state_->phase1_id;
    indirect.phase2_buffer_id = this->state_->phase2_id;
    indirect.max_draws = this->state_->max_draws;
    indirect.active = false;

    auto* world_ptr = &world;
    auto& reset = graph.add_pass("hiz_cull_reset");
    reset.set_phase(render_phases::kPrepare);
    reset.write_buffer(this->state_->stats_id);
    HIERRO_RETURN_IF_ERROR(reset.attach_compute_pipeline(this->config_.shader_path, "resetMain"));
    reset.on_execute([this](RenderContext& ctx) -> hierro::Status {
      if (!this->state_->stats) {
        return hierro::Ok();
      }
      HiZCullPush push;
      push.stats = this->state_->stats->address();
      ctx.push_data(push);
      ctx.dispatch(1);
      return hierro::Ok();
    });

    auto& phase1 = graph.add_pass("hiz_cull_phase1");
    phase1.set_phase(render_phases::kPrepare);
    phase1.read_buffer(this->state_->objects_id, this->state_->stats_id);
    phase1.write_buffer(this->state_->phase1_id, this->state_->visible_id, this->state_->stats_id);
    for (const auto image : this->state_->hiz_prev) {
      phase1.read(image);
    }
    HIERRO_RETURN_IF_ERROR(phase1.attach_compute_pipeline(this->config_.shader_path, "compMain"));
    phase1.on_execute([this, world_ptr](RenderContext& ctx) -> hierro::Status {
      return this->state_->available ? this->execute_cull(ctx, *world_ptr, true) : hierro::Ok();
    });

    auto& phase2 = graph.add_pass("hiz_cull_phase2");
    phase2.set_phase(render_phases::kGBuffer);
    phase2.read_buffer(this->state_->objects_id, this->state_->visible_id);
    for (const auto image : this->state_->hiz) {
      phase2.read(image);
    }
    phase2.write_buffer(this->state_->phase2_id, this->state_->stats_id);
    HIERRO_RETURN_IF_ERROR(phase2.attach_compute_pipeline(this->config_.shader_path, "compMain"));
    phase2.on_execute([this, world_ptr](RenderContext& ctx) -> hierro::Status {
      return this->state_->available ? this->execute_cull(ctx, *world_ptr, false) : hierro::Ok();
    });

    for (uint32_t i = 0; i < kHiZLevels; ++i) {
      auto& copy = graph.add_copy_pass(
        "hiz_copy_prev_" + std::to_string(i),
        this->state_->hiz[i],
        this->state_->hiz_prev[i]
      );
      copy.set_phase(render_phases::kGBuffer);
    }

    this->wire_main_renderer(graph);
    this->state_->available = true;
    return hierro::Ok();
  })
    .in_set<render_startup_sets::PostMain>()
    .after<HiZPlugin>();

  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status { return this->update_objects(world); }
    )
    .in_set<ExtractCullingSet>()
    .after<ExtractCoreSet>();

  app.add_system(Stage::Last, [this](World& world) -> hierro::Status {
    return this->publish_stats(world);
  });
  return hierro::Ok();
}

void HiZCullingPlugin::wire_main_renderer(RenderGraph& graph) {
  auto* main_renderer = graph.find_pass("deferred_gbuffer");
  auto* main_phase2 = graph.find_pass("deferred_gbuffer_phase2");
  if (!main_renderer) {
    main_renderer = graph.find_pass("mesh_render");
    main_phase2 = graph.find_pass("mesh_render_phase2");
  }
  auto* phase1 = graph.find_pass("hiz_cull_phase1");
  auto* hiz0 = graph.find_pass("hiz_0");
  if (main_renderer && phase1) {
    main_renderer->read_buffer(this->state_->phase1_id);
    main_renderer->after(*phase1);
  }
  if (!main_phase2) {
    return;
  }
  if (
    auto color = graph.find_image(std::string(graph_slots::kHdrColor));
    color && *color != SWAPCHAIN_ID
  ) {
    graph.export_image(*color);
  }
  main_phase2->set_enabled(true);
  main_phase2->read_buffer(this->state_->phase2_id);
  if (auto* phase2_compute = graph.find_pass("hiz_cull_phase2")) {
    main_phase2->after(*phase2_compute);
  }
  for (const auto image : this->state_->hiz) {
    main_phase2->read(image);
  }
  for (uint32_t i = 0; i < kHiZLevels; ++i) {
    if (auto* level = graph.find_pass("hiz_" + std::to_string(i))) {
      main_phase2->after(*level);
    }
  }
  if (auto* skybox = graph.find_pass("mesh_skybox")) {
    if (hiz0) {
      skybox->after(*hiz0);
    }
  }
  if (auto* lighting = graph.find_pass("deferred_lighting")) {
    lighting->after(*main_phase2);
  }
  if (auto* transparent = graph.find_pass("transparent_pbr")) {
    transparent->after(*main_phase2);
  }
}

hierro::Status HiZCullingPlugin::update_objects(World& world) {
  auto* settings = world.try_resource<HiZCullingSettings>();
  auto* indirect = world.try_resource<GpuIndirectDraws>();
  if (settings && !settings->enabled) {
    if (indirect) {
      indirect->active = false;
    }
    return hierro::Ok();
  }
  if (!this->state_->available) {
    return hierro::Ok();
  }
  auto* draws = world.try_resource<FrameDraws>();
  auto* visible = world.try_resource<VisibleDraws>();
  auto* camera = world.try_resource<FrameCamera>();
  if (!indirect || !draws || !visible || !camera || !this->state_->objects) {
    return hierro::Ok();
  }
  const uint32_t count =
    std::min<uint32_t>(static_cast<uint32_t>(draws->items.size()), this->state_->max_draws);
  this->state_->object_count = count;
  this->state_->packed_objects.resize(this->state_->max_draws);
  std::fill(
    this->state_->packed_objects.begin(),
    this->state_->packed_objects.end(),
    HiZObjectGpu {}
  );
  this->state_->visible_mask.assign(this->state_->max_draws, 0);
  for (const uint32_t index : visible->visible) {
    if (index < this->state_->max_draws) {
      this->state_->visible_mask[index] = 1;
    }
  }
  for (uint32_t i = 0; i < count; ++i) {
    const auto& draw = draws->items[i];
    if (
      this->state_->visible_mask[i] == 0 || draw.alpha_mode == AlphaMode::Blend
      || draw.mesh.index_count == 0
    ) {
      continue;
    }
    auto& object = this->state_->packed_objects[i];
    object.index_count = draw.mesh.index_count;
    object.flags = draw.local_bounds.valid ? 1u : 0u;
    if (!draw.local_bounds.valid) {
      continue;
    }
    glm::vec3 world_min(std::numeric_limits<float>::max());
    glm::vec3 world_max(-std::numeric_limits<float>::max());
    for (uint32_t corner = 0; corner < 8; ++corner) {
      const glm::vec3 local {
        (corner & 1u) != 0u ? draw.local_bounds.aabb_max.x : draw.local_bounds.aabb_min.x,
        (corner & 2u) != 0u ? draw.local_bounds.aabb_max.y : draw.local_bounds.aabb_min.y,
        (corner & 4u) != 0u ? draw.local_bounds.aabb_max.z : draw.local_bounds.aabb_min.z,
      };
      const glm::vec3 point = glm::vec3(draw.model * glm::vec4(local, 1.f));
      world_min = glm::min(world_min, point);
      world_max = glm::max(world_max, point);
    }
    object.aabb_min = glm::vec4(world_min, 1.f);
    object.aabb_max = glm::vec4(world_max, 1.f);
  }
  HIERRO_RETURN_IF_ERROR(this->state_->objects->write(
    this->state_->packed_objects.data(),
    this->state_->packed_objects.size() * sizeof(HiZObjectGpu)
  ));
  indirect->active = camera->valid && count > 0;
  return hierro::Ok();
}

hierro::Status HiZCullingPlugin::execute_cull(RenderContext& ctx, World& world, bool phase1) {
  const auto* settings = world.try_resource<HiZCullingSettings>();
  if (settings && !settings->enabled) {
    return hierro::Ok();
  }
  auto* indirect = world.try_resource<GpuIndirectDraws>();
  auto* camera = world.try_resource<FrameCamera>();
  if (
    !indirect || !indirect->active || !camera || !camera->valid || this->state_->object_count == 0
  ) {
    return hierro::Ok();
  }
  const auto extent = ctx.extent();
  if (extent.width != this->state_->prev_width || extent.height != this->state_->prev_height) {
    this->state_->history_valid = false;
  }
  const auto current_view_proj = camera->proj * camera->view;
  HiZCullUbo ubo;
  ubo.view_proj = phase1 ? this->state_->prev_view_proj : current_view_proj;
  ubo.screen = glm::vec4(
    float(std::max(extent.width, 1u)),
    float(std::max(extent.height, 1u)),
    1.f / float(std::max(extent.width, 1u)),
    1.f / float(std::max(extent.height, 1u))
  );
  ubo.camera_pos = glm::vec4(camera->camera_pos, 1.f);
  ubo.params = glm::uvec4(
    this->state_->object_count,
    phase1 ? (this->state_->history_valid ? 1u : 0u) : 1u,
    phase1 ? 1u : 2u,
    0u
  );
  HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));

  auto commands =
    phase1 ? this->state_->phase1_commands.get() : this->state_->phase2_commands.get();
  HiZCullPush push;
  push.objects = this->state_->objects->address();
  push.commands = commands->address();
  push.visible = this->state_->phase1_visible->address();
  push.stats = this->state_->stats->address();
  push.ubo = ubo_address;
  const auto& hiz = phase1 ? this->state_->hiz_prev : this->state_->hiz;
  for (uint32_t i = 0; i < kHiZLevels; ++i) {
    HIERRO_ASSIGN_OR_RETURN(auto image, ctx.sampled(hiz[i]));
    push.hiz_tex[i] = image.image;
    push.hiz_samp[i] = image.sampler;
  }
  ctx.push_data(push);
  ctx.dispatch((this->state_->object_count + kCullLocalSize - 1) / kCullLocalSize);
  if (phase1) {
    this->state_->prev_view_proj = current_view_proj;
    this->state_->prev_width = extent.width;
    this->state_->prev_height = extent.height;
    this->state_->history_valid = true;
  }
  return hierro::Ok();
}

hierro::Status HiZCullingPlugin::publish_stats(World& world) {
  const auto* settings = world.try_resource<HiZCullingSettings>();
  if (settings && !settings->enabled) {
    if (auto* stats = world.try_resource<CullingStats>(); stats) {
      stats->occlusion_culled = 0;
    }
    return hierro::Ok();
  }
  if (!this->state_->available || !this->state_->stats) {
    return hierro::Ok();
  }
  auto* stats = world.try_resource<CullingStats>();
  if (!stats) {
    return hierro::Ok();
  }
  HIERRO_RETURN_IF_ERROR(this->state_->stats->invalidate());
  const auto mapped = this->state_->stats->mapped();
  if (mapped.size() < 4 * sizeof(uint32_t)) {
    return hierro::Ok();
  }
  std::array<uint32_t, 4> values {};
  std::memcpy(values.data(), mapped.data(), values.size() * sizeof(uint32_t));
  stats->occlusion_culled = values[2];
  if (values[3] > 0) {
    stats->visible_draws = values[3] >= values[2] ? values[3] - values[2] : 0;
  }
  return hierro::Ok();
}

} // namespace hierro
