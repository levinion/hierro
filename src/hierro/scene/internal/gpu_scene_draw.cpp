#include "hierro/scene/internal/gpu_scene_draw.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/rhi/context.hpp"

namespace hierro::scene_internal {

hierro::Status prepare_gpu_scene_draws(
  RenderContext& ctx,
  World& world,
  const std::vector<DrawItem>& source,
  bool all_items,
  GpuAddress& out_address,
  uint32_t& out_count
) {
  auto& table = world.ensure_resource<GpuSceneDrawTable>();
  auto& slot = all_items ? table.all_items : table.items;
  const auto* frame_draws = world.try_resource<FrameDraws>();
  const uint64_t revision = frame_draws ? frame_draws->revision : 1u;
  const uint64_t frame_serial = ctx.frame_serial();
  if (slot.revision == revision && slot.frame_serial == frame_serial) {
    out_address = slot.valid ? slot.draw_address : GpuAddress(0);
    out_count = static_cast<uint32_t>(slot.gpu_draws.size());
    return hierro::Ok();
  }

  slot.gpu_draws.resize(source.size());
  slot.joint_matrices.clear();
  std::vector<size_t> matrix_offsets(source.size(), SIZE_MAX);
  for (size_t i = 0; i < source.size(); ++i) {
    const auto& draw = source[i];
    auto& gpu = slot.gpu_draws[i];
    gpu = GpuSceneDraw {};
    gpu.verts = draw.mesh.verts;
    gpu.indices = draw.mesh.indices;
    gpu.model = draw.model;
    gpu.normal_matrix = draw.normal_matrix;
    gpu.base_color = draw.base_color;
    gpu.emissive = glm::vec4(draw.emissive, 0.f);
    gpu.color_tint = draw.color_tint;
    gpu.emissive_add = draw.emissive_add;
    gpu.metallic = draw.metallic;
    gpu.roughness = draw.roughness;
    gpu.normal_scale = draw.normal_scale;
    gpu.alpha_cutoff = draw.alpha_cutoff;
    gpu.albedo_tex = draw.albedo.image;
    gpu.albedo_samp = draw.albedo.sampler;
    gpu.mr_tex = draw.metallic_roughness.image;
    gpu.mr_samp = draw.metallic_roughness.sampler;
    gpu.normal_tex = draw.normal_map.image;
    gpu.normal_samp = draw.normal_map.sampler;
    gpu.skin_weights_address = draw.mesh.skin_weights;
    if (draw.mesh.skin_weights != 0 && !draw.joint_matrices.empty()) {
      matrix_offsets[i] = slot.joint_matrices.size();
      slot.joint_matrices.insert(
        slot.joint_matrices.end(),
        draw.joint_matrices.begin(),
        draw.joint_matrices.end()
      );
    }
  }

  GpuAddress joint_base = 0;
  if (!slot.joint_matrices.empty()) {
    HIERRO_ASSIGN_OR_RETURN(
      joint_base,
      ctx.upload_transient(
        slot.joint_matrices.data(),
        slot.joint_matrices.size() * sizeof(glm::mat4),
        16
      )
    );
  }
  for (size_t i = 0; i < source.size(); ++i) {
    if (matrix_offsets[i] == SIZE_MAX) {
      slot.gpu_draws[i].skinning_valid = 0;
      slot.gpu_draws[i].joint_matrices_address = 0;
      continue;
    }
    slot.gpu_draws[i].skinning_valid = 1;
    slot.gpu_draws[i].joint_matrices_address =
      joint_base + static_cast<GpuAddress>(matrix_offsets[i] * sizeof(glm::mat4));
  }

  if (slot.gpu_draws.empty()) {
    slot.draw_address = 0;
    slot.valid = false;
  } else {
    HIERRO_ASSIGN_OR_RETURN(
      slot.draw_address,
      ctx.upload_transient(
        slot.gpu_draws.data(),
        slot.gpu_draws.size() * sizeof(GpuSceneDraw),
        16
      )
    );
    slot.valid = true;
  }
  slot.revision = revision;
  slot.frame_serial = frame_serial;
  out_address = slot.valid ? slot.draw_address : GpuAddress(0);
  out_count = static_cast<uint32_t>(slot.gpu_draws.size());
  return hierro::Ok();
}

} // namespace hierro::scene_internal
