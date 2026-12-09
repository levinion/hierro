#include "hierro/scene/pbr/secondary_camera_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/pbr_ubo.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <string>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  struct alignas(16) SecondarySkyUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 background_color { 0.08f, 0.10f, 0.14f, 1.f };
    uint32_t env_cubemap_tex = UINT32_MAX;
    uint32_t env_cubemap_sampler = UINT32_MAX;
    float env_intensity = 1.f;
    float pad0 = 0.f;
    glm::vec4 env_rotation { 1.f, 0.f, 0.f, 0.f };
  };

  static_assert(sizeof(SecondarySkyUbo) == 128);

  struct SecondarySkyPush {
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SecondarySkyPush) == 8);

  const SecondaryCameraFrame*
  find_camera(const FrameSecondaryCameras& cameras, std::string_view image_name) {
    for (const auto& camera : cameras.cameras) {
      if (camera.image_name == image_name) {
        return &camera;
      }
    }
    return nullptr;
  }

  FrameCamera to_frame_camera(const SecondaryCameraFrame& source) {
    FrameCamera camera;
    camera.view = source.view;
    camera.proj = source.proj;
    camera.proj_unjittered = source.proj;
    camera.view_proj_unjittered = source.proj * source.view;
    camera.camera_world = glm::inverse(source.view);
    camera.camera_pos = source.camera_pos;
    camera.fov_y_deg = source.fov_y_deg;
    camera.near_plane = source.near_plane;
    camera.far_plane = source.far_plane;
    camera.aspect_ratio = source.aspect_ratio;
    camera.valid = true;
    camera.layers = source.layers;
    return camera;
  }
} // namespace

SecondaryCameraPlugin::SecondaryCameraPlugin(SecondaryCameraConfig config) :
  config_(std::move(config)) {}

std::string_view SecondaryCameraPlugin::name() const {
  return "secondary_camera";
}

std::optional<std::string_view> SecondaryCameraPlugin::slot() const {
  return "secondary_camera";
}

std::vector<PluginId> SecondaryCameraPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> SecondaryCameraPlugin::after_slots() const {
  return { "shadow_provider" };
}

hierro::Status SecondaryCameraPlugin::build(App& app) {
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto* world_ptr = &world;
    for (const auto& spec : this->config_.targets) {
      if (spec.image_name.empty()) {
        continue;
      }
      const auto color = graph.add_color_target(spec.format, spec.extent);
      const auto depth = graph.add_depth_target(Format::eD32Sfloat, spec.extent);
      graph.bind_image(spec.image_name, color);
      graph.export_image(color);

      std::array<ImageId, 4> shadow_maps {};
      std::array<uint32_t, 4> shadow_resolutions { 2048, 2048, 2048, 2048 };
      uint32_t shadow_count = 0;
      for (uint32_t i = 0; i < shadow_maps.size(); ++i) {
        const auto shadow = graph.find_image("scene.shadow_map." + std::to_string(i));
        if (!shadow) {
          continue;
        }
        shadow_maps[shadow_count++] = *shadow;
        if (const auto extent = graph.image_extent(*shadow); extent && extent->width > 0) {
          shadow_resolutions[i] = extent->width;
        }
      }

      auto& pass = graph.add_pass("secondary_cam_" + spec.image_name);
      pass.set_phase(render_phases::kMainOpaque);
      for (uint32_t i = 0; i < shadow_count; ++i) {
        pass.read(shadow_maps[i]);
      }
      pass.write_color(ColorAttachment { color, LoadOp::eClear, { 0.04f, 0.05f, 0.08f, 1.f } });
      pass.write_depth(DepthAttachment { depth, LoadOp::eClear, 1.f, 0 });
      RETURN_IF_ERROR(pass.attach_pipeline(
        this->config_.mesh_shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .fragment_entry = "fragMain",
        }
      ));
      ASSIGN_OR_RETURN(
        auto* mask_pipeline,
        pass.create_pipeline(
          this->config_.mesh_shader_path,
          GraphicsPipelineState {
            .cull_mode = CullMode::eBack,
            .fragment_entry = "fragMaskMain",
          }
        )
      );
      ASSIGN_OR_RETURN(
        auto* blend_pipeline,
        pass.create_pipeline(
          this->config_.mesh_shader_path,
          GraphicsPipelineState {
            .cull_mode = CullMode::eNone,
            .depth_compare = CompareOp::eLessOrEqual,
            .depth_write = false,
            .blend = BlendMode::eAlpha,
            .fragment_entry = "fragMain",
          }
        )
      );

      pass.on_execute(
        [world_ptr,
         image_name = spec.image_name,
         shadow_maps,
         shadow_count,
         shadow_resolutions,
         mask_pipeline,
         blend_pipeline](RenderContext& ctx) -> hierro::Status {
          const auto* secondary = world_ptr->try_resource<FrameSecondaryCameras>();
          if (!secondary) {
            return hierro::Ok();
          }
          const auto* frame = find_camera(*secondary, image_name);
          if (!frame) {
            return hierro::Ok();
          }
          const auto camera = to_frame_camera(*frame);
          const auto* lights = world_ptr->try_resource<FrameLights>();
          const auto* draws = world_ptr->try_resource<FrameDraws>();
          const auto* environment = world_ptr->try_resource<Environment>();
          if (!lights || !draws || !environment) {
            return hierro::Ok();
          }
          const auto* cascades = world_ptr->try_resource<FrameShadowCascades>();
          std::array<SampledImage, 4> shadows {};
          for (uint32_t i = 0; i < shadow_count; ++i) {
            ASSIGN_OR_RETURN(shadows[i], ctx.sampled(shadow_maps[i]));
          }
          const uint32_t active_cascades =
            cascades && lights->cast_shadows ? std::min(shadow_count, cascades->count) : 0u;
          scene_internal::SceneFrameUbo frame_ubo;
          scene_internal::fill_scene_frame_ubo(
            frame_ubo,
            camera,
            *lights,
            *environment,
            frame->environment,
            cascades,
            active_cascades,
            shadow_resolutions,
            shadows,
            true
          );
          ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame_ubo));
          const auto planes = scene_internal::extract_frustum_planes(camera.proj * camera.view);
          const auto visible_draw = [&](uint32_t index) {
            if (index >= draws->all_items.size()) {
              return false;
            }
            const auto& draw = draws->all_items[index];
            return draw.layers.intersects(frame->layers)
              && (!draw.local_bounds.valid
                  || scene_internal::sphere_in_frustum(
                    planes,
                    draw.world_sphere_center,
                    draw.world_sphere_radius
                  ));
          };
          const auto draw_batch = [&](bool masked) -> hierro::Status {
            for (uint32_t index = 0; index < draws->all_items.size(); ++index) {
              const auto& draw = draws->all_items[index];
              if (
                draw.alpha_mode == AlphaMode::Blend
                || (draw.alpha_mode == AlphaMode::Mask) != masked || !visible_draw(index)
              ) {
                continue;
              }
              ASSIGN_OR_RETURN(
                auto joint_matrices_address,
                scene_internal::upload_joint_matrices(ctx, draw)
              );
              const auto draw_ubo =
                scene_internal::make_scene_draw_ubo(draw, joint_matrices_address);
              ASSIGN_OR_RETURN(auto draw_address, ctx.upload_transient(draw_ubo));
              ctx.push_data(
                scene_internal::SceneMeshPush {
                  draw.mesh.verts,
                  draw.mesh.indices,
                  frame_address,
                  draw_address,
                  {},
                }
              );
              ctx.draw(draw.mesh.index_count);
            }
            return hierro::Ok();
          };
          RETURN_IF_ERROR(draw_batch(false));
          bool has_masked = false;
          for (uint32_t index = 0; index < draws->all_items.size(); ++index) {
            if (draws->all_items[index].alpha_mode == AlphaMode::Mask && visible_draw(index)) {
              has_masked = true;
              break;
            }
          }
          if (has_masked) {
            RETURN_IF_ERROR(ctx.bind_pipeline(mask_pipeline));
            RETURN_IF_ERROR(draw_batch(true));
          }

          std::vector<uint32_t> transparent;
          for (uint32_t index = 0; index < draws->all_items.size(); ++index) {
            if (draws->all_items[index].alpha_mode == AlphaMode::Blend && visible_draw(index)) {
              transparent.push_back(index);
            }
          }
          if (!transparent.empty()) {
            std::sort(
              transparent.begin(),
              transparent.end(),
              [&draws, &camera](uint32_t a, uint32_t b) {
                const glm::vec3 pa = glm::vec3(draws->all_items[a].model[3]) - camera.camera_pos;
                const glm::vec3 pb = glm::vec3(draws->all_items[b].model[3]) - camera.camera_pos;
                return glm::dot(pa, pa) > glm::dot(pb, pb);
              }
            );
            RETURN_IF_ERROR(ctx.bind_pipeline(blend_pipeline));
            for (const uint32_t index : transparent) {
              const auto& draw = draws->all_items[index];
              ASSIGN_OR_RETURN(
                auto joint_matrices_address,
                scene_internal::upload_joint_matrices(ctx, draw)
              );
              const auto draw_ubo =
                scene_internal::make_scene_draw_ubo(draw, joint_matrices_address);
              ASSIGN_OR_RETURN(auto draw_address, ctx.upload_transient(draw_ubo));
              ctx.push_data(
                scene_internal::SceneMeshPush {
                  draw.mesh.verts,
                  draw.mesh.indices,
                  frame_address,
                  draw_address,
                  {},
                }
              );
              ctx.draw(draw.mesh.index_count);
            }
          }
          return hierro::Ok();
        }
      );

      if (!spec.draw_skybox) {
        continue;
      }
      auto& skybox = graph.add_pass("secondary_sky_" + spec.image_name);
      skybox.set_phase(render_phases::kSkybox);
      skybox.write_color(ColorAttachment { color, LoadOp::eLoad, {} });
      skybox.write_depth(DepthAttachment { depth, LoadOp::eLoad, 1.f, 0 });
      RETURN_IF_ERROR(skybox.attach_pipeline(
        this->config_.skybox_shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eNone,
          .depth_compare = CompareOp::eLessOrEqual,
          .depth_test = true,
          .depth_write = false,
        }
      ));
      skybox.on_execute(
        [world_ptr, image_name = spec.image_name](RenderContext& ctx) -> hierro::Status {
          const auto* secondary = world_ptr->try_resource<FrameSecondaryCameras>();
          const auto* environment = world_ptr->try_resource<Environment>();
          if (!secondary || !environment) {
            return hierro::Ok();
          }
          const auto* frame = find_camera(*secondary, image_name);
          if (!frame) {
            return hierro::Ok();
          }
          const auto camera = to_frame_camera(*frame);
          SecondarySkyUbo ubo;
          ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
          ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
          ubo.background_color = glm::vec4(environment->background_color, 1.f);
          if (frame->environment.valid) {
            ubo.env_cubemap_tex = frame->environment.cubemap.texture;
            ubo.env_cubemap_sampler = frame->environment.cubemap.sampler;
            ubo.env_intensity = frame->environment.intensity;
            ubo.env_rotation = frame->environment.rotation;
          }
          ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(SecondarySkyPush { ubo_address });
          ctx.draw(3);
          return hierro::Ok();
        }
      );
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
