#include "hierro/scene/mesh_render_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) MeshUbo {
    glm::mat4 model { 1.f };
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::mat4 light_view_proj { 1.f };
    glm::mat4 normal_matrix { 1.f };
    glm::vec4 base_color { 1.f };
    glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
    glm::vec4 light_color { 1.f };
    glm::vec4 emissive { 0.f };
    glm::vec4 camera_pos { 0.f };
    float metallic = 0.f;
    float roughness = 0.5f;
    float shadow_bias = 0.002f;
    float shadow_texel = 1.f / 2048.f;
    uint32_t has_albedo = 0;
    uint32_t has_metallic_roughness = 0;
    uint32_t use_shadow = 0;
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t mr_tex = UINT32_MAX;
    uint32_t mr_samp = UINT32_MAX;
    uint32_t shadow_tex = UINT32_MAX;
    uint32_t shadow_samp = UINT32_MAX;
    float shadow_pad0 = 0.f;
    float shadow_pad1 = 0.f;
    float shadow_pad2 = 0.f;
    alignas(16) glm::vec4 sky_zenith { 0.f };
    alignas(16) glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 sun_dir { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
    float ibl_intensity = 0.85f;
    float normal_scale = 1.f;
    uint32_t has_normal = 0;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t point_light_count = 0;
    uint32_t point_light_pad0 = 0;
    uint32_t point_light_pad1 = 0;
    alignas(16) std::array<PointLightData, FrameSceneData::kMaxPointLights> point_lights {};
  };

  static_assert(sizeof(MeshUbo) == 832);
  static_assert(offsetof(MeshUbo, sky_zenith) == 464);
  static_assert(offsetof(MeshUbo, point_lights) == 576);

  struct alignas(16) SkyUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    alignas(16) glm::vec4 sky_zenith { 0.f };
    alignas(16) glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 sun_dir { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
  };

  static_assert(sizeof(SkyUbo) == 160);

  struct alignas(16) ShadowUbo {
    glm::mat4 model { 1.f };
    glm::mat4 light_view_proj { 1.f };
  };

  static_assert(sizeof(ShadowUbo) == 128);

  struct MeshPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    GpuAddress ubo = 0;
  };

  struct SkyPush {
    GpuAddress ubo = 0;
  };

  glm::vec4 normalized_light_direction(const glm::vec3& direction) {
    const float length_sq = glm::dot(direction, direction);
    const glm::vec3 value =
      length_sq > 0.000001f ? glm::normalize(direction) : glm::vec3(0.f, 0.f, -1.f);
    return glm::vec4(value, 0.f);
  }
} // namespace

MeshRenderPlugin::MeshRenderPlugin(MeshRenderConfig config) : config_(std::move(config)) {}

std::string_view MeshRenderPlugin::name() const {
  return "mesh_render";
}

hierro::Status MeshRenderPlugin::build(App& app) {
  if (!app.has_plugin<ScenePlugin>()) {
    app.add_plugin<ScenePlugin>();
  }

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    const uint32_t shadow_size = std::max(1u, this->config_.shadow_map_size);
    const bool shadows = this->config_.enable_shadows;
    ImageId shadow_map = INVALID_IMAGE_ID;
    auto* world_ptr = &world;

    if (shadows) {
      shadow_map = graph.add_depth_target(Format::eD32Sfloat, { shadow_size, shadow_size });
      auto& shadow_pass = graph.add_pass("mesh_shadow");
      shadow_pass.write_depth(DepthAttachment { shadow_map, LoadOp::eClear, 1.f, 0 });
      RETURN_IF_ERROR(shadow_pass.attach_pipeline(
        this->config_.shadow_shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eFront, .fragment_entry = "" }
      ));
      shadow_pass.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
        const auto& frame = world_ptr->resource<FrameSceneData>();
        if (!frame.cast_shadows) {
          return hierro::Ok();
        }
        for (const auto& draw : frame.draws) {
          ShadowUbo ubo { draw.model, frame.light_view_proj };
          ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(MeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
          ctx.draw(draw.mesh.index_count);
        }
        return hierro::Ok();
      });
    }

    auto& pass = graph.add_pass("mesh_render");
    pass.write_color(
      ColorAttachment { this->config_.target, LoadOp::eClear, this->config_.clear_color }
    );
    ImageId depth = INVALID_IMAGE_ID;
    if (this->config_.create_depth) {
      depth = graph.add_depth_target(Format::eD32Sfloat);
      pass.write(depth);
    }
    if (shadows) {
      pass.read(shadow_map);
    }
    RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eBack }
    ));

    pass.on_execute(
      [world_ptr, shadows, shadow_map, shadow_size](RenderContext& ctx) -> hierro::Status {
        const auto& frame = world_ptr->resource<FrameSceneData>();
        SampledImage shadow {};
        if (shadows) {
          ASSIGN_OR_RETURN(shadow, ctx.sampled(shadow_map));
        }
        for (const auto& draw : frame.draws) {
          MeshUbo ubo;
          ubo.model = draw.model;
          ubo.view = frame.view;
          ubo.proj = frame.proj;
          ubo.light_view_proj = frame.light_view_proj;
          ubo.normal_matrix = glm::transpose(glm::inverse(draw.model));
          ubo.base_color = draw.base_color;
          ubo.light_dir = normalized_light_direction(frame.light_dir);
          ubo.light_color = glm::vec4(frame.light_color * frame.light_intensity, 1.f);
          ubo.emissive = glm::vec4(draw.emissive, 0.f);
          ubo.camera_pos = glm::vec4(frame.camera_pos, 1.f);
          ubo.metallic = draw.metallic;
          ubo.roughness = draw.roughness;
          ubo.shadow_bias = frame.shadow_bias;
          ubo.shadow_texel = 1.f / float(shadow_size);
          ubo.has_albedo =
            draw.albedo.image != UINT32_MAX && draw.albedo.sampler != UINT32_MAX ? 1u : 0u;
          ubo.has_metallic_roughness = draw.metallic_roughness.image != UINT32_MAX
              && draw.metallic_roughness.sampler != UINT32_MAX
            ? 1u
            : 0u;
          ubo.use_shadow = shadows && frame.cast_shadows ? 1u : 0u;
          ubo.albedo_tex = draw.albedo.image;
          ubo.albedo_samp = draw.albedo.sampler;
          ubo.mr_tex = draw.metallic_roughness.image;
          ubo.mr_samp = draw.metallic_roughness.sampler;
          ubo.shadow_tex = shadow.image;
          ubo.shadow_samp = shadow.sampler;
          ubo.sky_zenith = glm::vec4(frame.environment.sky_zenith, 0.f);
          ubo.sky_horizon = glm::vec4(frame.environment.sky_horizon, 0.f);
          ubo.ground_color = glm::vec4(frame.environment.ground_color, 0.f);
          const glm::vec4 sun_direction = normalized_light_direction(frame.light_dir);
          ubo.sun_dir = glm::vec4(-sun_direction.x, -sun_direction.y, -sun_direction.z, 0.f);
          ubo.sun_color = glm::vec4(frame.light_color * frame.light_intensity, 1.f);
          ubo.ibl_intensity = frame.environment.ibl_intensity;
          ubo.normal_scale = draw.normal_scale;
          ubo.has_normal =
            draw.normal_map.image != UINT32_MAX && draw.normal_map.sampler != UINT32_MAX ? 1u : 0u;
          ubo.normal_tex = draw.normal_map.image;
          ubo.normal_samp = draw.normal_map.sampler;
          ubo.point_light_count =
            std::min(frame.point_light_count, FrameSceneData::kMaxPointLights);
          for (uint32_t i = 0; i < ubo.point_light_count; ++i) {
            ubo.point_lights[i] = frame.point_lights[i];
          }
          ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(MeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
          ctx.draw(draw.mesh.index_count);
        }
        return hierro::Ok();
      }
    );

    if (this->config_.enable_skybox) {
      auto& skybox = graph.add_pass("mesh_skybox");
      skybox.after(pass);
      skybox.write_color(
        ColorAttachment { this->config_.target, LoadOp::eLoad, this->config_.clear_color }
      );
      if (depth != INVALID_IMAGE_ID) {
        skybox.write_depth(DepthAttachment { depth, LoadOp::eLoad, 1.f, 0 });
      }
      GraphicsPipelineState skybox_state {
        .cull_mode = CullMode::eNone,
        .depth_compare = CompareOp::eLessOrEqual,
        .depth_test = depth != INVALID_IMAGE_ID,
        .depth_write = false,
      };
      RETURN_IF_ERROR(skybox.attach_pipeline(this->config_.skybox_shader_path, skybox_state));
      skybox.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
        const auto& frame = world_ptr->resource<FrameSceneData>();
        if (!frame.environment.draw_skybox) {
          return hierro::Ok();
        }
        SkyUbo ubo;
        ubo.inv_view_proj = glm::inverse(frame.proj * frame.view);
        ubo.camera_pos = glm::vec4(frame.camera_pos, 1.f);
        ubo.sky_zenith = glm::vec4(frame.environment.sky_zenith, 0.f);
        ubo.sky_horizon = glm::vec4(frame.environment.sky_horizon, 0.f);
        ubo.ground_color = glm::vec4(frame.environment.ground_color, 0.f);
        const glm::vec4 sun_direction = normalized_light_direction(frame.light_dir);
        ubo.sun_dir = glm::vec4(-sun_direction.x, -sun_direction.y, -sun_direction.z, 0.f);
        ubo.sun_color = glm::vec4(frame.light_color * frame.light_intensity, 1.f);
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(SkyPush { ubo_address });
        ctx.draw(3);
        return hierro::Ok();
      });
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
