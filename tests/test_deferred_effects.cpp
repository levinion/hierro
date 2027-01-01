#include "scene_test_support.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/scene/internal/gpu_culling.hpp"
#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/scene/pbr/pbr_plugin.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/contact_shadows_plugin.hpp"
#include "hierro/scene/render_quality.hpp"
#include <chrono>
#include <filesystem>
#include <thread>
#if defined(HIERRO_HAS_IPC)
  #include "hierro/ipc/remote_plugin.hpp"
  #include "hierro/render/app/shader_hot_reload_plugin.hpp"
  #include <unistd.h>
#endif

namespace {

constexpr uint32_t kW = 64;
constexpr uint32_t kH = 64;
constexpr float kNearPlane = 0.1f;
constexpr float kFarPlane = 20.f;
constexpr float kNearDepth = 3.8f;
constexpr float kFarDepth = 4.f;

struct TestColorTargetPlugin final: hierro::Plugin {
  std::string_view name() const override {
    return "external_gbuffer_test_target";
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return { hierro::plugin_id<hierro::RenderPlugin>() };
  }

  hierro::Status build(hierro::App& app) override {
    auto* render = app.world().try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("external G-Buffer target requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  }
};

struct FullGraphTargetsPlugin final: hierro::Plugin {
  std::string_view name() const override {
    return "full_graph_targets";
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return { hierro::plugin_id<hierro::RenderPlugin>() };
  }

  hierro::Status build(hierro::App& app) override {
    auto* render = app.world().try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("full graph regression requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  }
};

struct ExternalGBufferUpstream final: hierro::Plugin {
  std::string_view name() const override {
    return "external_gbuffer_upstream";
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return {
      hierro::plugin_id<hierro::RenderPlugin>(),
      hierro::plugin_id<TestColorTargetPlugin>(),
    };
  }

  hierro::Status build(hierro::App& app) override {
    auto* render = app.world().try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("external G-Buffer upstream requires RenderPlugin");
    }

    std::vector<uint8_t> albedo(kW * kH * 4);
    std::vector<float> normal(kW * kH * 4);
    std::vector<uint8_t> material(kW * kH * 4);
    std::vector<float> depth(kW * kH);
    for (uint32_t y = 0; y < kH; ++y) {
      for (uint32_t x = 0; x < kW; ++x) {
        const size_t pixel = size_t(y) * kW + x;
        const bool near_half = x < kW / 2;
        const uint8_t height = near_half ? 230 : 170;
        albedo[pixel * 4 + 0] = height;
        albedo[pixel * 4 + 1] = near_half ? 170 : 130;
        albedo[pixel * 4 + 2] = 90;
        albedo[pixel * 4 + 3] = 0; // metallic
        normal[pixel * 4 + 0] = 0.f; // world +Z
        normal[pixel * 4 + 1] = 0.f;
        normal[pixel * 4 + 2] = 1.f;
        normal[pixel * 4 + 3] = 0.8f;
        material[pixel * 4 + 0] = 0;
        material[pixel * 4 + 1] = 0;
        material[pixel * 4 + 2] = 0;
        material[pixel * 4 + 3] = 255; // valid geometry
        const float linear = near_half ? kNearDepth : kFarDepth;
        depth[pixel] = kNearPlane / linear;
      }
    }

    hierro::TextureDesc albedo_desc;
    albedo_desc.width = kW;
    albedo_desc.height = kH;
    albedo_desc.format = hierro::Format::eR8G8B8A8Unorm;
    albedo_desc.data = albedo.data();
    albedo_desc.filter = hierro::TextureFilter::eNearest;
    HIERRO_ASSIGN_OR_RETURN(
      auto albedo_handle,
      render->resources().create_texture("test.upstream.albedo", albedo_desc)
    );

    hierro::TextureDesc normal_desc;
    normal_desc.width = kW;
    normal_desc.height = kH;
    normal_desc.format = hierro::Format::eR32G32B32A32F;
    normal_desc.data = normal.data();
    normal_desc.filter = hierro::TextureFilter::eNearest;
    HIERRO_ASSIGN_OR_RETURN(
      auto normal_handle,
      render->resources().create_texture("test.upstream.normal", normal_desc)
    );

    hierro::TextureDesc material_desc = albedo_desc;
    material_desc.data = material.data();
    HIERRO_ASSIGN_OR_RETURN(
      auto material_handle,
      render->resources().create_texture("test.upstream.material", material_desc)
    );

    hierro::TextureDesc depth_desc;
    depth_desc.width = kW;
    depth_desc.height = kH;
    depth_desc.format = hierro::Format::eR32Sfloat;
    depth_desc.data = depth.data();
    depth_desc.filter = hierro::TextureFilter::eNearest;
    HIERRO_ASSIGN_OR_RETURN(
      auto depth_handle,
      render->resources().create_texture("test.upstream.depth", depth_desc)
    );

    auto* albedo_texture = render->resources().get(albedo_handle);
    auto* normal_texture = render->resources().get(normal_handle);
    auto* material_texture = render->resources().get(material_handle);
    auto* depth_texture = render->resources().get(depth_handle);
    if (!albedo_texture || !normal_texture || !material_texture || !depth_texture) {
      return hierro::FailedPrecondition("external G-Buffer textures were not retained");
    }

    auto& graph = render->graph();
    const auto albedo_image = graph.import_texture(*albedo_texture, "external.albedo");
    const auto normal_image = graph.import_texture(*normal_texture, "external.normal");
    const auto material_image = graph.import_texture(*material_texture, "external.material");
    const auto depth_image = graph.import_texture(*depth_texture, "external.depth");
    auto& targets = app.world().ensure_resource<hierro::SceneTargets>();
    auto& gbuffer = app.world().ensure_resource<hierro::GbufferTargets>();
    targets.main_depth = depth_image;
    gbuffer.albedo = albedo_image;
    gbuffer.normal = normal_image;
    gbuffer.material = material_image;
    return hierro::Ok();
  }
};

hierro::Status setup_external_scene(hierro::World& world) {
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 0.f }, { 0.f, 0.f, -1.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera::perspective(50.f, kNearPlane, kFarPlane),
    hierro::AmbientOcclusion {},
    hierro::ContactShadows { .max_distance = 8.f, .max_steps = 64, .thickness = 2.f }
  );
  hierro::DirectionalLight light;
  light.direction = glm::normalize(glm::vec3(0.95f, 0.f, -0.312f));
  light.color = { 1.f, 0.92f, 0.82f };
  light.intensity = 3.f;
  light.cast_shadows = false;
  world.spawn(light);
  auto& environment = world.resource<hierro::Environment>();
  environment.ambient_intensity = 0.8f;
  environment.diffuse_model = hierro::DiffuseModel::Eon;
  return hierro::Ok();
}

uint64_t luma_sum(const hierro::ReadbackImage& readback) {
  uint64_t sum = 0;
  for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
    sum += readback.pixels[i] + readback.pixels[i + 1] + readback.pixels[i + 2];
  }
  return sum;
}

size_t changed_pixels(const hierro::ReadbackImage& a, const hierro::ReadbackImage& b, int threshold = 2) {
  size_t changed = 0;
  const size_t count = std::min(a.pixels.size(), b.pixels.size());
  for (size_t i = 0; i + 2 < count; i += 4) {
    const int lhs = a.pixels[i] + a.pixels[i + 1] + a.pixels[i + 2];
    const int rhs = b.pixels[i] + b.pixels[i + 1] + b.pixels[i + 2];
    if (std::abs(lhs - rhs) > threshold) {
      ++changed;
    }
  }
  return changed;
}

hierro::Status run_external_gbuffer_effects() {
  hierro::AmbientOcclusion ao_defaults;
  test::check(
    ao_defaults.enabled && ao_defaults.radius == 0.65f && ao_defaults.slice_count == 3
      && ao_defaults.steps_per_slice == 4 && ao_defaults.multi_bounce,
    "AmbientOcclusion defaults match the GTAO contract"
  );
  hierro::ContactShadows shadow_defaults;
  test::check(
    shadow_defaults.enabled && shadow_defaults.max_distance == 4.f
      && shadow_defaults.max_steps == 16 && shadow_defaults.thickness == 0.15f,
    "ContactShadows defaults match the contact shadows contract"
  );
  hierro::Environment environment;
  test::check(
    environment.diffuse_model == hierro::DiffuseModel::Eon,
    "Environment defaults to the Eon diffuse model"
  );

  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { kW, kH });
  app.add_plugin<TestColorTargetPlugin>();
  app.add_plugin<ExternalGBufferUpstream>();
  constexpr auto color = hierro::ImageId { 1 };
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig deferred;
  deferred.target = color;
  deferred.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
  app.add_plugin<hierro::GtaoPlugin>();
  app.add_plugin<hierro::ContactShadowsPlugin>();
  app.add_system(hierro::Stage::Startup, setup_external_scene);
  HIERRO_RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("external G-Buffer test requires RenderDevice");
  }
  auto& graph = render->graph();
  const auto& targets = app.world().resource<hierro::SceneTargets>();
  const auto& gbuffer = app.world().resource<hierro::GbufferTargets>();
  const auto& gtao = app.world().resource<hierro::GtaoTargets>();
  const auto& contact = app.world().resource<hierro::ContactShadowTargets>();
  test::check(
    gbuffer.albedo != hierro::ImageId{}
      && gbuffer.normal != hierro::ImageId{}
      && gbuffer.material != hierro::ImageId{}
      && targets.main_depth != hierro::ImageId{}
      && gtao.ao_filtered != hierro::ImageId{}
      && contact.contact_shadow != hierro::ImageId{},
    "typed scene targets drive AO and contact shadow consumers"
  );
  const auto pass_by_name = [&](std::string_view name) -> const hierro::Pass* {
    for (const auto& info : graph.pass_infos()) {
      if (info.name == name) {
        return graph.pass(info.id);
      }
    }
    return nullptr;
  };
  test::check(
    graph.pass(targets.main_pass) == nullptr
      && graph.pass(targets.main_phase2_pass) == nullptr
      && pass_by_name("gtao") != nullptr && pass_by_name("gtao_blur") != nullptr
      && pass_by_name("contact_shadows") != nullptr,
    "pre-bound G-Buffer targets skip geometry passes while effects still register"
  );

  HIERRO_ASSIGN_OR_RETURN(auto both, render->get_renderer().readback_image(color));
  test::check(luma_sum(both) > 0, "external 2.5D G-Buffer produces a non-black frame");

  auto& camera_component = app.world().registry().get<hierro::AmbientOcclusion>(
    *app.world().registry().view<hierro::AmbientOcclusion>().begin()
  );
  auto& shadow_component = app.world().registry().get<hierro::ContactShadows>(
    *app.world().registry().view<hierro::ContactShadows>().begin()
  );
  camera_component.enabled = false;
  shadow_component.enabled = false;
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto plain, render->get_renderer().readback_image(color));
  test::check(luma_sum(plain) > 0, "external G-Buffer frame remains lit with effects disabled");

  camera_component.enabled = true;
  shadow_component.enabled = false;
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto ao_only, render->get_renderer().readback_image(color));
  test::check(
    changed_pixels(plain, ao_only, 1) > 8,
    "GTAO modulates the external 2.5D G-Buffer lighting"
  );

  camera_component.enabled = false;
  shadow_component.enabled = true;
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto shadow_only, render->get_renderer().readback_image(color));
  test::check(
    changed_pixels(plain, shadow_only, 1) > 8,
    "contact shadows modulate the external 2.5D G-Buffer lighting"
  );
  return hierro::Ok();
}

hierro::Status run_camera_effect_opt_in() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 });
  app.add_plugin<hierro::PbrPlugin>(hierro::PbrConfig { .renderer =
                                                          hierro::MainRendererMode::Deferred });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(hierro::Transform {}, hierro::Camera {});
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::RenderExtract, app.world()));

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("opt-in test requires RenderDevice");
  }
  auto& graph = render->graph();
  const auto& hiz_targets = app.world().resource<hierro::HiZTargets>();
  const auto lookup_pass = [&](std::string_view name) -> hierro::Pass* {
    for (const auto& info : graph.pass_infos()) {
      if (info.name == name) {
        return graph.pass(info.id);
      }
    }
    return nullptr;
  };
  const auto check_disabled = [&](std::string_view name) {
    auto* pass = lookup_pass(name);
    const auto message = std::string(name) + " is disabled without a camera component";
    test::check(pass != nullptr && !pass->enabled(), message.c_str());
  };
  check_disabled("ssr_trace");
  check_disabled("ssgi_trace");
  check_disabled("ssr_svgf_temporal");
  check_disabled("ssr_svgf_atrous_0");
  check_disabled("ssgi_svgf_temporal");
  check_disabled("ssgi_svgf_atrous_0");
  check_disabled("gtao");
  check_disabled("contact_shadows");
  for (size_t i = 0; i < hiz_targets.passes.size(); ++i) {
    auto* pass = graph.pass(hiz_targets.passes[i]);
    const auto message = "hiz_" + std::to_string(i) + " is disabled without a camera component";
    test::check(pass != nullptr && !pass->enabled(), message.c_str());
  }
  check_disabled("taa_resolve");
  check_disabled("taa_copy_history");
  check_disabled("bloom_prefilter");

  auto camera_view = app.world().registry().view<hierro::Camera>();
  if (!camera_view.empty()) {
    const auto camera_entity = *camera_view.begin();
    app.world().registry().emplace<hierro::ScreenSpaceReflections>(camera_entity);
    HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::RenderExtract, app.world()));
    auto* hiz = graph.pass(hiz_targets.passes.empty() ? hierro::PassId{} : hiz_targets.passes[0]);
    test::check(
      hiz != nullptr && hiz->enabled(),
      "HiZ stays active when the camera enables screen-space reflections"
    );
    app.world().registry().remove<hierro::ScreenSpaceReflections>(camera_entity);
    HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::RenderExtract, app.world()));
    test::check(
      hiz != nullptr && !hiz->enabled(),
      "HiZ idles again when screen-space reflections are removed"
    );
    app.world().registry().emplace<hierro::AmbientOcclusion>(camera_entity);
    HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::RenderExtract, app.world()));
    test::check(
      hiz != nullptr && hiz->enabled(),
      "HiZ stays active when the camera only enables GTAO"
    );
    app.world().registry().remove<hierro::AmbientOcclusion>(camera_entity);
    HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::RenderExtract, app.world()));
    test::check(
      hiz != nullptr && !hiz->enabled(),
      "HiZ idles again when GTAO is removed"
    );
  }
  return hierro::Ok();
}

hierro::Status run_full_deferred_hiz_effects() {
  constexpr auto scene_color = hierro::ImageId { 1 };
  constexpr auto output_color = hierro::ImageId { 2 };
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::AssetPlugin>();
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { 64, 64, hierro::Format::eR8G8B8A8Unorm }
  );
  app.add_plugin<FullGraphTargetsPlugin>();

  hierro::PbrConfig pbr;
  pbr.renderer = hierro::MainRendererMode::Deferred;
  pbr.occlusion = hierro::OcclusionCullingMode::HiZ;
  auto builder = hierro::PbrPlugin::build_group(pbr);
  hierro::DeferredPbrConfig deferred;
  deferred.target = scene_color;
  deferred.hdr_target = false;
  builder.set<hierro::DeferredPbrPlugin>(deferred);
  hierro::PostProcessConfig post;
  post.output_target = output_color;
  builder.set<hierro::PostProcessPlugin>(post);
  app.add_plugins(std::move(builder));
  app.add_plugin<hierro::FreeCameraPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 1.f, 5.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera::perspective(60.f, 0.1f, 100.f),
      hierro::FreeCamera {},
      hierro::Bloom {},
      hierro::AmbientOcclusion {},
      hierro::ContactShadows {},
      hierro::ScreenSpaceReflections {},
      hierro::ScreenSpaceGi {},
      hierro::TemporalAntiAliasing {},
      hierro::Skybox {}
    );
    hierro::DirectionalLight light;
    light.direction = { -0.4f, -1.f, -0.5f };
    light.intensity = 3.f;
    world.spawn(light);
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto status = app.update();
  test::check(status.has_value(), "full Deferred + HiZ + effects graph compiles");
  if (!status) {
    std::printf("%s\n", status.error().message.c_str());
    return hierro::Ok();
  }
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "full Deferred + HiZ + effects has RenderDevice");
  if (render) {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(output_color));
    test::check(!readback.pixels.empty(), "full Deferred + HiZ + effects renders a frame");
    const auto& graph = render->graph();
    const auto& hiz_targets = app.world().resource<hierro::HiZTargets>();
    hierro::ImageId raw_ao {};
    for (const auto& entry : graph.debug_images()) {
      if (entry.name == "scene.ao.raw") {
        raw_ao = entry.id;
        break;
      }
    }
    const auto infos = graph.pass_infos();
    const hierro::RenderGraph::PassInfo* gtao_info = nullptr;
    const hierro::RenderGraph::PassInfo* blur_info = nullptr;
    for (const auto& info : infos) {
      if (info.name == "gtao") {
        gtao_info = &info;
      } else if (info.name == "gtao_blur") {
        blur_info = &info;
      }
    }
    const auto reads = [](const hierro::RenderGraph::PassInfo* info, hierro::ImageId id) {
      return info
        && std::find(info->reads.begin(), info->reads.end(), id) != info->reads.end();
    };
    test::check(
      raw_ao != hierro::ImageId{}
        && graph.image_format(raw_ao) == hierro::Format::eR16G16F
        && !hiz_targets.levels.empty() && reads(gtao_info, hiz_targets.levels[0]),
      "GTAO stores linear depth in raw AO and reads the half-resolution Hi-Z level"
    );
    test::check(
      blur_info && blur_info->reads.size() == 1 && blur_info->reads.front() == raw_ao,
      "GTAO blur reads only the raw AO texture"
    );

    auto* gpu_state = app.world().try_resource<hierro::scene_internal::GpuCullingState>();
    auto& shadow_settings = app.world().resource<hierro::CascadedShadowSettings>();
    const std::array<uint32_t, 3> cascade_counts { 1u, 2u, 4u };
    const std::array<const char*, 3> cascade_messages {
      "deferred_lighting + CSM + GPU culling renders with 1 cascade",
      "deferred_lighting + CSM + GPU culling renders with 2 cascades",
      "deferred_lighting + CSM + GPU culling renders with 4 cascades",
    };
    for (size_t index = 0; index < cascade_counts.size(); ++index) {
      shadow_settings.enabled = true;
      shadow_settings.cascade_count = cascade_counts[index];
      HIERRO_RETURN_IF_ERROR(app.update());
      const auto& frame_cascades = app.world().resource<hierro::FrameShadowCascades>();
      bool cull_states_ok = gpu_state && gpu_state->created && gpu_state->shadow_cascade_count > 0;
      if (cull_states_ok) {
        for (uint32_t cascade = 0; cascade < gpu_state->shadow_cascade_count; ++cascade) {
          const bool expected = gpu_state->enabled && cascade < cascade_counts[index];
          const auto& scope = gpu_state->shadow[cascade];
          auto* reset = graph.pass(scope.reset_pass);
          auto* cull = graph.pass(scope.cull_pass);
          cull_states_ok = cull_states_ok && reset && cull
            && reset->enabled() == expected && cull->enabled() == expected;
        }
      }
      test::check(
        frame_cascades.count == cascade_counts[index] && cull_states_ok,
        cascade_messages[index]
      );
    }
    shadow_settings.cascade_count = 4;
  }
  HIERRO_RETURN_IF_ERROR(app.update());
  return hierro::Ok();
}

struct DeferredAovRequestPlugin final: hierro::Plugin {
  std::string_view name() const override {
    return "deferred_aov_request";
  }

  hierro::Status build(hierro::App& app) override {
    auto& request = app.world().ensure_resource<hierro::SceneAovRequest>();
    request.albedo = true;
    request.normal = true;
    return hierro::Ok();
  }
};

hierro::Status run_deferred_aov_contract() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 16, 16 });
  app.add_plugin<DeferredAovRequestPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("deferred AOV test requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig config;
  config.target = hierro::ImageId { 1 };
  config.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(config);
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
  const auto& gbuffer = app.world().resource<hierro::GbufferTargets>();
  const auto& aov = app.world().resource<hierro::SceneAovTargets>();
  test::check(
    aov.albedo != hierro::ImageId{} && aov.normal != hierro::ImageId{}
      && aov.albedo == gbuffer.albedo && aov.normal == gbuffer.normal,
    "DeferredPbrPlugin publishes requested G-Buffer albedo and normal AOV targets"
  );
  return hierro::Ok();
}

hierro::Status run_hdr_chain_wiring() {
  constexpr auto scene_color = hierro::ImageId { 1 };
  constexpr auto output_color = hierro::ImageId { 2 };
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::AssetPlugin>();
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { 64, 64, hierro::Format::eR8G8B8A8Unorm }
  );
  app.add_plugin<FullGraphTargetsPlugin>();

  hierro::PbrConfig pbr;
  pbr.renderer = hierro::MainRendererMode::Deferred;
  pbr.occlusion = hierro::OcclusionCullingMode::HiZ;
  auto builder = hierro::PbrPlugin::build_group(pbr);
  hierro::DeferredPbrConfig deferred;
  deferred.target = scene_color;
  deferred.hdr_target = false;
  builder.set<hierro::DeferredPbrPlugin>(deferred);
  hierro::PostProcessConfig post;
  post.output_target = output_color;
  builder.set<hierro::PostProcessPlugin>(post);
  app.add_plugins(std::move(builder));
  app.add_plugin<hierro::FreeCameraPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 1.f, 5.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera::perspective(60.f, 0.1f, 100.f),
      hierro::FreeCamera {},
      hierro::Bloom {},
      hierro::AmbientOcclusion {},
      hierro::ContactShadows {},
      hierro::ScreenSpaceReflections {},
      hierro::ScreenSpaceGi {},
      hierro::TemporalAntiAliasing {},
      hierro::Skybox {}
    );
    hierro::DirectionalLight light;
    light.direction = { -0.4f, -1.f, -0.5f };
    light.intensity = 3.f;
    world.spawn(light);
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.finish());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("HDR chain test requires RenderDevice");
  }
  const auto contains = [](const std::vector<hierro::ImageId>& ids, hierro::ImageId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
  };
  const auto pass_infos = [&]() { return render->graph().pass_infos(); };
  const auto find_pass = [](const std::vector<hierro::RenderGraph::PassInfo>& infos,
                            std::string_view name) -> const hierro::RenderGraph::PassInfo* {
    const auto found = std::find_if(
      infos.begin(),
      infos.end(),
      [name](const hierro::RenderGraph::PassInfo& info) { return info.name == name; }
    );
    return found == infos.end() ? nullptr : &*found;
  };
  const auto check_steady_cache = [&](const char* message) -> hierro::Status {
    HIERRO_RETURN_IF_ERROR(app.update());
    HIERRO_RETURN_IF_ERROR(app.update());
    const auto compiles = render->graph().plan_compile_count();
    HIERRO_RETURN_IF_ERROR(app.update());
    test::check(
      render->graph().last_frame_used_cached_plan()
        && render->graph().plan_compile_count() == compiles,
      message
    );
    return hierro::Ok();
  };

  HIERRO_RETURN_IF_ERROR(app.update());
  auto camera_view = app.world().registry().view<hierro::Camera>();
  test::check(!camera_view.empty(), "HDR chain test has a camera entity");
  const auto camera_entity = camera_view.empty() ? entt::null : *camera_view.begin();
  HIERRO_RETURN_IF_ERROR(app.update());
  {
    const auto infos = pass_infos();
    const auto* taa = find_pass(infos, "taa_resolve");
    const auto* ssgi = find_pass(infos, "ssgi_composite");
    const auto* tonemap = find_pass(infos, "post_tonemap");
    const auto* bloom = find_pass(infos, "bloom_prefilter");
    test::check(
      taa && ssgi && tonemap && bloom && !taa->writes.empty() && !ssgi->writes.empty(),
      "HDR chain passes expose their output targets"
    );
    if (taa && ssgi && tonemap && bloom && !taa->writes.empty() && !ssgi->writes.empty()) {
      const auto taa_output = taa->writes.front();
      const auto ssgi_output = ssgi->writes.front();
      const auto& targets = app.world().resource<hierro::SceneTargets>();
      test::check(
        targets.hdr_color == taa_output,
        "HDR chain resolves to TAA output after multiple frames"
      );
      test::check(
        contains(tonemap->reads, taa_output) && !contains(tonemap->reads, ssgi_output),
        "post_tonemap consumes TAA output rather than raw SSGI output"
      );
      test::check(
        contains(bloom->reads, taa_output),
        "bloom prefilter consumes TAA output"
      );
    }
  }
  HIERRO_RETURN_IF_ERROR(
    check_steady_cache("steady HDR chain frames reuse the cached FramePlan")
  );

  if (camera_entity != entt::null) {
    app.world().registry().get<hierro::ScreenSpaceReflections>(camera_entity).enabled = false;
    HIERRO_RETURN_IF_ERROR(app.update());
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  {
    const auto infos = pass_infos();
    const auto* ssgi_trace = find_pass(infos, "ssgi_trace");
    const auto* taa = find_pass(infos, "taa_resolve");
    const auto* tonemap = find_pass(infos, "post_tonemap");
    test::check(
      ssgi_trace && taa && tonemap && !taa->writes.empty(),
      "HDR chain passes stay scheduled after disabling SSR"
    );
    if (ssgi_trace && taa && tonemap && !taa->writes.empty()) {
      const auto taa_output = taa->writes.front();
      const auto& targets = app.world().resource<hierro::SceneTargets>();
      test::check(
        contains(ssgi_trace->reads, scene_color),
        "disabling SSR feeds base scene color into SSGI"
      );
      test::check(
        targets.hdr_color == taa_output && contains(tonemap->reads, taa_output),
        "disabling SSR keeps post_tonemap on TAA output"
      );
    }
  }
  HIERRO_RETURN_IF_ERROR(
    check_steady_cache("steady cached plan survives disabling SSR")
  );

  if (camera_entity != entt::null) {
    app.world().registry().get<hierro::TemporalAntiAliasing>(camera_entity).enabled = false;
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  {
    const auto& camera = app.world().resource<hierro::FrameCamera>();
    test::check(
      matrix_near(camera.proj, camera.proj_unjittered),
      "disabled TAA leaves the camera projection unjittered"
    );
    const auto infos = pass_infos();
    const auto* ssgi = find_pass(infos, "ssgi_composite");
    const auto* taa = find_pass(infos, "taa_resolve");
    const auto* tonemap = find_pass(infos, "post_tonemap");
    test::check(
      ssgi && taa && tonemap && !ssgi->writes.empty() && !taa->writes.empty(),
      "HDR chain passes expose outputs after disabling TAA"
    );
    if (ssgi && taa && tonemap && !ssgi->writes.empty() && !taa->writes.empty()) {
      const auto ssgi_output = ssgi->writes.front();
      const auto taa_output = taa->writes.front();
      const auto& targets = app.world().resource<hierro::SceneTargets>();
      test::check(
        targets.hdr_color == ssgi_output,
        "disabling TAA leaves the HDR chain tail at SSGI output"
      );
      test::check(
        contains(tonemap->reads, ssgi_output) && !contains(tonemap->reads, taa_output),
        "disabling TAA makes post_tonemap consume SSGI output"
      );
    }
  }
  HIERRO_RETURN_IF_ERROR(
    check_steady_cache("steady cached plan survives disabling TAA")
  );

  if (camera_entity != entt::null) {
    app.world().registry().get<hierro::ScreenSpaceGi>(camera_entity).enabled = false;
    HIERRO_RETURN_IF_ERROR(app.update());
    const auto& targets = app.world().resource<hierro::SceneTargets>();
    test::check(
      targets.hdr_color == scene_color,
      "disabling every HDR effect leaves the chain at base scene color"
    );
  }
  HIERRO_RETURN_IF_ERROR(
    check_steady_cache("steady cached plan survives disabling all HDR effects")
  );
  return hierro::Ok();
}

hierro::Status run_color_chain_resolution() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  auto& graph = renderer->graph();
  const auto noop = [](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); };
  const auto base = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto ssr_out = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto ssgi_out = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto taa_out = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  const auto final_out = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& ssr_trace = graph.add_pass("chain_ssr_trace").write(ssr_out).on_execute(noop);
  auto& ssr_composite = graph.add_pass("chain_ssr_composite").read(ssr_out).on_execute(noop);
  auto& ssgi_trace = graph.add_pass("chain_ssgi_trace").write(ssgi_out).on_execute(noop);
  auto& ssgi_composite =
    graph.add_pass("chain_ssgi_composite").read(ssgi_out).on_execute(noop);
  auto& taa_resolve = graph.add_pass("chain_taa_resolve").write(taa_out).on_execute(noop);
  auto& taa_copy = graph.add_pass("chain_taa_copy").read(taa_out).on_execute(noop);
  auto& tonemap = graph.add_pass("chain_tonemap").write(final_out).on_execute(noop);

  hierro::SceneColorChain chain;
  // Register in reverse stage order to exercise stable ordering by ColorStageOrder.
  const auto taa = chain.register_stage(hierro::ColorStageDesc {
    .order = static_cast<int32_t>(hierro::ColorStageOrder::AntiAliasing),
    .output = taa_out,
    .input_passes = { taa_resolve.id() },
    .controlled_passes = { taa_resolve.id(), taa_copy.id() },
  });
  const auto ssgi = chain.register_stage(hierro::ColorStageDesc {
    .order = static_cast<int32_t>(hierro::ColorStageOrder::Ssgi),
    .output = ssgi_out,
    .input_passes = { ssgi_trace.id(), ssgi_composite.id() },
    .controlled_passes = { ssgi_trace.id(), ssgi_composite.id() },
  });
  const auto ssr = chain.register_stage(hierro::ColorStageDesc {
    .order = static_cast<int32_t>(hierro::ColorStageOrder::Ssr),
    .output = ssr_out,
    .input_passes = { ssr_trace.id(), ssr_composite.id() },
    .controlled_passes = { ssr_trace.id(), ssr_composite.id() },
  });
  chain.register_consumer(tonemap.id());
  hierro::SceneTargets targets;
  targets.base_hdr_color = base;

  const auto reads = [&](hierro::PassId id, hierro::ImageId image) {
    for (const auto& info : graph.pass_infos()) {
      if (info.id != id) {
        continue;
      }
      return std::find(info.reads.begin(), info.reads.end(), image) != info.reads.end();
    }
    return false;
  };
  const auto pass_enabled = [&](hierro::PassId id) {
    auto* pass = graph.pass(id);
    return pass && pass->enabled();
  };

  chain.resolve(graph, targets);
  test::check(
    targets.hdr_color == base && chain.active_input(ssr) == base
      && chain.active_input(ssgi) == base && chain.active_input(taa) == base,
    "all-disabled color chain resolves to base scene color"
  );
  test::check(
    !pass_enabled(ssr_trace.id()) && !pass_enabled(ssgi_trace.id())
      && !pass_enabled(taa_resolve.id()) && reads(tonemap.id(), base),
    "all-disabled color chain disables stage passes and binds consumers to base color"
  );

  chain.set_enabled(ssr, false);
  chain.set_enabled(ssgi, false);
  chain.set_enabled(taa, true);
  chain.resolve(graph, targets);
  test::check(
    chain.active_input(ssr) == base && chain.active_input(ssgi) == base
      && chain.active_input(taa) == base && targets.hdr_color == taa_out,
    "enabling TAA with SSR and SSGI off feeds base color into TAA"
  );
  test::check(
    reads(taa_resolve.id(), base) && reads(tonemap.id(), taa_out)
      && pass_enabled(taa_resolve.id()) && pass_enabled(taa_copy.id())
      && !pass_enabled(ssr_trace.id()) && !pass_enabled(ssgi_trace.id()),
    "TAA-only chain wires resolve input and terminal consumer to TAA output"
  );

  chain.set_enabled(ssr, true);
  chain.set_enabled(ssgi, true);
  chain.set_enabled(taa, true);
  chain.resolve(graph, targets);
  test::check(
    chain.active_input(ssr) == base && chain.active_input(ssgi) == ssr_out
      && chain.active_input(taa) == ssgi_out && targets.hdr_color == taa_out,
    "out-of-order stage registration resolves in ascending ColorStageOrder"
  );
  test::check(
    reads(ssr_trace.id(), base) && reads(ssr_composite.id(), base)
      && reads(ssgi_trace.id(), ssr_out) && reads(ssgi_composite.id(), ssr_out)
      && reads(taa_resolve.id(), ssgi_out) && reads(tonemap.id(), taa_out),
    "all-enabled chain binds every stage and consumer to its upstream color"
  );

  chain.set_enabled(ssr, false);
  chain.set_enabled(ssgi, true);
  chain.set_enabled(taa, false);
  chain.resolve(graph, targets);
  test::check(
    chain.active_input(ssr) == base && chain.active_input(ssgi) == base
      && chain.active_input(taa) == ssgi_out && targets.hdr_color == ssgi_out,
    "SSGI-only chain bypasses disabled stages and resolves to SSGI output"
  );
  test::check(
    reads(ssgi_trace.id(), base) && reads(tonemap.id(), ssgi_out)
      && pass_enabled(ssgi_trace.id()) && !pass_enabled(taa_resolve.id()),
    "SSGI-only chain updates dynamic reads after upstream toggles"
  );

  chain.set_enabled(ssr, false);
  chain.set_enabled(ssgi, false);
  chain.set_enabled(taa, false);
  chain.resolve(graph, targets);
  test::check(
    targets.hdr_color == base && chain.resolved_color() == base
      && chain.active_input(ssr) == base && chain.active_input(ssgi) == base
      && chain.active_input(taa) == base && reads(tonemap.id(), base)
      && !pass_enabled(ssgi_trace.id()),
    "disabling all chain stages restores base color and disables controlled passes"
  );

  hierro::SceneColorChain sparse_chain;
  hierro::SceneTargets sparse;
  sparse.hdr_color = hierro::ImageId { 777 };
  sparse_chain.resolve(graph, sparse);
  test::check(
    sparse.hdr_color == hierro::ImageId { 777 }
      && sparse_chain.resolved_color() == hierro::ImageId {},
    "SceneColorChain resolve preserves hdr_color when base_hdr_color is empty"
  );
  return hierro::Ok();
}

hierro::Status run_render_quality_presets() {
  hierro::ScreenSpaceReflections ssr_defaults;
  test::check(
    ssr_defaults.max_roughness == 0.45f,
    "Screen-space reflections default max roughness is 0.45"
  );
  test::check(
    hierro::render_quality_name(hierro::RenderQuality::Low) == "low"
      && hierro::render_quality_name(hierro::RenderQuality::Medium) == "medium"
      && hierro::render_quality_name(hierro::RenderQuality::High) == "high",
    "RenderQuality names are lowercase protocol tokens"
  );
  test::check(
    hierro::parse_render_quality("low") == hierro::RenderQuality::Low
      && hierro::parse_render_quality("MEDIUM") == hierro::RenderQuality::Medium
      && hierro::parse_render_quality("High") == hierro::RenderQuality::High
      && !hierro::parse_render_quality("ultra").has_value(),
    "render quality parser is case-insensitive and rejects unknown presets"
  );

  hierro::World world;
  const auto primary = world.spawn(
    hierro::Camera {},
    hierro::AmbientOcclusion {
      .slice_count = 1,
      .steps_per_slice = 2,
      .bilateral_blur = false,
    },
    hierro::ContactShadows {},
    hierro::ScreenSpaceReflections {},
    hierro::ScreenSpaceGi {}
  );
  const auto secondary = world.spawn(
    hierro::Camera { .order = 1 },
    hierro::AmbientOcclusion {}
  );
  world.ensure_resource<hierro::CascadedShadowSettings>();
  const auto& registry = world.registry();

  hierro::apply_render_quality(world, hierro::RenderQuality::Low);
  const auto& low_ao = registry.get<hierro::AmbientOcclusion>(primary);
  const auto& low_shadow = registry.get<hierro::ContactShadows>(primary);
  const auto& low_ssr = registry.get<hierro::ScreenSpaceReflections>(primary);
  const auto& low_ssgi = registry.get<hierro::ScreenSpaceGi>(primary);
  const auto& low_csm = world.resource<hierro::CascadedShadowSettings>();
  test::check(
    world.resource<hierro::RenderQualityState>().preset == hierro::RenderQuality::Low
      && low_ao.enabled && low_ao.slice_count == 1 && low_ao.steps_per_slice == 3
      && low_ao.bilateral_blur && !low_shadow.enabled && low_ssr.enabled
      && low_ssr.max_steps == 8 && low_ssr.max_roughness == 0.30f && !low_ssgi.enabled
      && low_csm.enabled && low_csm.cascade_count == 1 && low_csm.max_distance == 30.f,
    "Low quality applies the low-cost effect parameters"
  );
  test::check(
    registry.get<hierro::AmbientOcclusion>(secondary).slice_count == 3,
    "quality presets only modify the primary camera"
  );

  hierro::apply_render_quality(world, hierro::RenderQuality::Medium);
  const auto& medium_ao = registry.get<hierro::AmbientOcclusion>(primary);
  const auto& medium_shadow = registry.get<hierro::ContactShadows>(primary);
  const auto& medium_ssr = registry.get<hierro::ScreenSpaceReflections>(primary);
  const auto& medium_ssgi = registry.get<hierro::ScreenSpaceGi>(primary);
  const auto& medium_csm = world.resource<hierro::CascadedShadowSettings>();
  test::check(
    world.resource<hierro::RenderQualityState>().preset == hierro::RenderQuality::Medium
      && medium_ao.slice_count == 2 && medium_ao.steps_per_slice == 3
      && medium_shadow.enabled && medium_shadow.max_steps == 8
      && medium_ssr.max_steps == 12 && medium_ssr.max_roughness == 0.40f
      && medium_ssgi.enabled && medium_ssgi.max_steps == 8
      && medium_csm.enabled && medium_csm.cascade_count == 2
      && medium_csm.max_distance == 50.f,
    "Medium quality applies the balanced effect parameters"
  );

  hierro::apply_render_quality(world, hierro::RenderQuality::High);
  const auto& high_ao = registry.get<hierro::AmbientOcclusion>(primary);
  const auto& high_shadow = registry.get<hierro::ContactShadows>(primary);
  const auto& high_ssr = registry.get<hierro::ScreenSpaceReflections>(primary);
  const auto& high_ssgi = registry.get<hierro::ScreenSpaceGi>(primary);
  const auto& high_csm = world.resource<hierro::CascadedShadowSettings>();
  test::check(
    world.resource<hierro::RenderQualityState>().preset == hierro::RenderQuality::High
      && high_ao.slice_count == 3 && high_ao.steps_per_slice == 4
      && high_shadow.max_steps == 16 && high_ssr.max_steps == 16
      && high_ssr.max_roughness == 0.55f && high_ssgi.max_steps == 12
      && high_csm.enabled && high_csm.cascade_count == 4
      && high_csm.max_distance == 80.f,
    "High quality applies the full effect parameters"
  );

  hierro::World sparse;
  const auto sparse_camera = sparse.spawn(hierro::Camera {}, hierro::AmbientOcclusion {});
  hierro::apply_render_quality(sparse, hierro::RenderQuality::Medium);
  test::check(
    sparse.registry().get<hierro::AmbientOcclusion>(sparse_camera).slice_count == 2
      && !sparse.registry().all_of<hierro::ContactShadows>(sparse_camera)
      && !sparse.registry().all_of<hierro::ScreenSpaceReflections>(sparse_camera)
      && !sparse.registry().all_of<hierro::ScreenSpaceGi>(sparse_camera)
      && !sparse.has_resource<hierro::CascadedShadowSettings>(),
    "quality presets do not create unmounted effect components"
  );
  return hierro::Ok();
}

#if defined(HIERRO_HAS_IPC)
hierro::Status run_render_scale_remote_rpc() {
  hierro::App app;
  app.add_plugin<hierro::RemotePlugin>(hierro::RemoteConfig { .enabled = false });
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 160, 90 });
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
  auto* remote = app.world().try_resource<hierro::RemoteServer>();
  test::check(remote != nullptr, "render scale RPC test has RemoteServer");
  if (!remote) {
    return hierro::Ok();
  }
  const auto missing = remote->call(
    "render/set_scale",
    hierro::IpcJson { { "other", 1.0 } }
  );
  test::check(
    !missing && missing.error().code == hierro::Code::InvalidArgument,
    "render/set_scale requires a scale parameter"
  );
  const auto non_numeric = remote->call(
    "render/set_scale",
    hierro::IpcJson { { "scale", "half" } }
  );
  const auto too_small = remote->call(
    "render/set_scale",
    hierro::IpcJson { { "scale", 0.24 } }
  );
  const auto too_large = remote->call(
    "render/set_scale",
    hierro::IpcJson { { "scale", 2.01 } }
  );
  test::check(
    !non_numeric && non_numeric.error().code == hierro::Code::InvalidArgument
      && !too_small && too_small.error().code == hierro::Code::InvalidArgument
      && !too_large && too_large.error().code == hierro::Code::InvalidArgument,
    "render/set_scale rejects non-numeric and out-of-range values"
  );
  const auto result = remote->call(
    "render/set_scale",
    hierro::IpcJson { { "scale", 0.5 } }
  );
  bool extents_ok = false;
  if (result && result->is_object()) {
    const auto* extent = hierro::ipc_json::member(*result, "render_extent");
    if (extent && extent->is_array()) {
      const auto& values = extent->get<hierro::IpcJson::array_t>();
      extents_ok = values.size() == 2 && values[0].get<double>() == 80.0
        && values[1].get<double>() == 45.0;
    }
  }
  test::check(
    result && (*result)["ok"].get<bool>()
      && std::abs((*result)["scale"].get<double>() - 0.5) < 0.0001 && extents_ok,
    "render/set_scale updates the graph and returns scale and render extent"
  );
  const auto stats = remote->call("render/stats");
  test::check(
    stats && (*stats)["render_scale"].is_number()
      && std::abs((*stats)["render_scale"].get<double>() - 0.5) < 0.0001,
    "render/stats reports the active render scale"
  );
  test::check(
    stats && (*stats)["headless"].get<bool>(),
    "render/stats reports headless mode"
  );
  const auto* resources = stats ? hierro::ipc_json::member(*stats, "resources") : nullptr;
  test::check(
    resources && resources->is_object() && resources->contains("meshes")
      && resources->contains("textures") && resources->contains("buffers")
      && (*resources)["meshes"].is_number() && (*resources)["textures"].is_number()
      && (*resources)["buffers"].is_number(),
    "render/stats reports GPU resource counts"
  );
  return hierro::Ok();
}

bool png_header_matches(
  const std::filesystem::path& path,
  uint32_t width,
  uint32_t height
) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return false;
  }
  unsigned char bytes[24] {};
  input.read(reinterpret_cast<char*>(bytes), sizeof(bytes));
  if (!input) {
    return false;
  }
  const unsigned char signature[8] { 137, 80, 78, 71, 13, 10, 26, 10 };
  for (size_t i = 0; i < sizeof(signature); ++i) {
    if (bytes[i] != signature[i]) {
      return false;
    }
  }
  const auto read_be32 = [](const unsigned char* data) {
    return (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16)
      | (uint32_t(data[2]) << 8) | uint32_t(data[3]);
  };
  return read_be32(bytes + 16) == width && read_be32(bytes + 20) == height;
}

hierro::Status run_render_remote_agent_tools() {
  hierro::App app;
  app.add_plugin<hierro::RemotePlugin>(hierro::RemoteConfig { .enabled = false });
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { 64, 48, hierro::Format::eR8G8B8A8Unorm }
  );
  app.add_plugin<hierro::ShaderHotReloadPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render || !render->renderer) {
      return hierro::FailedPrecondition("agent tools test requires RenderDevice");
    }
    auto& graph = render->graph();
    auto& swap = graph.add_pass("swap_clear").write_swapchain().clear_color(0.f, 1.f, 0.f, 1.f);
    swap.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
    const auto mid = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    graph.set_debug_name(mid, "test.mid");
    graph.export_image(mid);
    auto& mid_pass = graph.add_pass("mid_clear").write_color(
      hierro::ColorAttachment { mid, hierro::LoadOp::eClear, { 0.f, 0.f, 1.f, 1.f } }
    );
    mid_pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
    const auto hdr = graph.add_color_target(hierro::Format::eR16G16B16A16F);
    graph.set_debug_name(hdr, "test.hdr");
    graph.export_image(hdr);
    auto& hdr_pass = graph.add_pass("hdr_clear").write_color(
      hierro::ColorAttachment { hdr, hierro::LoadOp::eClear, { 4.f, 0.f, 0.f, 1.f } }
    );
    hdr_pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
    const auto r8 = graph.add_color_target(hierro::Format::eR8Unorm);
    graph.set_debug_name(r8, "test.r8");
    graph.export_image(r8);
    auto& r8_pass = graph.add_pass("r8_clear").write_color(
      hierro::ColorAttachment { r8, hierro::LoadOp::eClear, { 0.5f, 0.f, 0.f, 1.f } }
    );
    r8_pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
    const auto rg8 = graph.add_color_target(hierro::Format::eR8G8Unorm);
    graph.set_debug_name(rg8, "test.rg8");
    graph.export_image(rg8);
    auto& rg8_pass = graph.add_pass("rg8_clear").write_color(
      hierro::ColorAttachment { rg8, hierro::LoadOp::eClear, { 0.25f, 0.75f, 0.f, 1.f } }
    );
    rg8_pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
    const auto rg16 = graph.add_color_target(hierro::Format::eR16G16F);
    graph.set_debug_name(rg16, "test.rg16");
    graph.export_image(rg16);
    auto& rg16_pass = graph.add_pass("rg16_clear").write_color(
      hierro::ColorAttachment { rg16, hierro::LoadOp::eClear, { 0.25f, 0.5f, 0.f, 1.f } }
    );
    rg16_pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto* remote = app.world().try_resource<hierro::RemoteServer>();
  test::check(remote != nullptr, "agent tools test has RemoteServer");
  if (!remote) {
    return hierro::Ok();
  }
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto stats = remote->call("render/stats");
  bool extent_ok = false;
  if (stats) {
    const auto* display = hierro::ipc_json::member(*stats, "display_extent");
    if (display && display->is_array()) {
      const auto& values = display->get<hierro::IpcJson::array_t>();
      extent_ok = values.size() == 2 && values[0].get<double>() == 64.0
        && values[1].get<double>() == 48.0;
    }
  }
  test::check(
    stats && (*stats)["headless"].get<bool>() && extent_ok,
    "render/stats reports headless output extent"
  );
  const auto graph_info = remote->call("render/graph");
  bool images_ok = false;
  if (graph_info) {
    const auto* images = hierro::ipc_json::member(*graph_info, "images");
    if (images && images->is_array()) {
      const auto& array = images->get<hierro::IpcJson::array_t>();
      const auto find_image = [&](std::string_view name) -> const hierro::IpcJson* {
        for (const auto& item : array) {
          if (item.is_object() && item.contains("name") && item["name"].is_string()
              && item["name"].get<std::string>() == name) {
            return &item;
          }
        }
        return nullptr;
      };
      const auto* swapchain = find_image("swapchain");
      const auto* mid = find_image("test.mid");
      const auto* r8 = find_image("test.r8");
      const auto* rg8 = find_image("test.rg8");
      const auto* rg16 = find_image("test.rg16");
      images_ok = !array.empty() && array.front()["name"].get<std::string>() == "swapchain"
        && swapchain && swapchain->contains("format") && swapchain->contains("extent")
        && swapchain->contains("samples")
        && mid && (*mid)["format"].get<std::string>() == "R8G8B8A8Unorm"
        && mid->contains("extent") && (*mid)["samples"].get<double>() == 1.0
        && r8 && (*r8)["format"].get<std::string>() == "R8Unorm"
        && rg8 && (*rg8)["format"].get<std::string>() == "R8G8Unorm"
        && rg16 && (*rg16)["format"].get<std::string>() == "R16G16F";
    }
  }
  test::check(images_ok, "render/graph lists capturable images with format and extent");

  const auto missing_path = remote->call("render/screenshot");
  const auto missing_path_with_image = remote->call(
    "render/screenshot",
    hierro::IpcJson { { "image", "test.mid" } }
  );
  test::check(
    !missing_path && !missing_path_with_image
      && missing_path.error().code == hierro::Code::InvalidArgument
      && missing_path_with_image.error().code == hierro::Code::InvalidArgument,
    "render/screenshot validates required parameters"
  );
  const auto suffix = std::to_string(::getpid());
  const auto swap_path = std::filesystem::path("/tmp") / ("hierro-test-swap-" + suffix + ".png");
  const auto mid_path = std::filesystem::path("/tmp") / ("hierro-test-mid-" + suffix + ".png");
  const auto hdr_path = std::filesystem::path("/tmp") / ("hierro-test-hdr-" + suffix + ".png");
  const auto r8_path = std::filesystem::path("/tmp") / ("hierro-test-r8-" + suffix + ".png");
  const auto rg8_path = std::filesystem::path("/tmp") / ("hierro-test-rg8-" + suffix + ".png");
  const auto rg16_path = std::filesystem::path("/tmp") / ("hierro-test-rg16-" + suffix + ".png");
  std::error_code remove_error;
  for (const auto& path : { swap_path, mid_path, hdr_path, r8_path, rg8_path, rg16_path }) {
    std::filesystem::remove(path, remove_error);
  }

  const auto invalid_image = remote->call(
    "render/screenshot",
    hierro::IpcJson {
      { "path", swap_path.string() },
      { "image", "does.not.exist" },
    }
  );
  test::check(
    !invalid_image && invalid_image.error().code == hierro::Code::InvalidArgument,
    "render/screenshot rejects unknown image names"
  );
  const auto swap_shot = remote->call(
    "render/screenshot",
    hierro::IpcJson { { "path", swap_path.string() } }
  );
  test::check(
    swap_shot && (*swap_shot)["ok"].get<bool>()
      && (*swap_shot)["image"].get<std::string>() == "swapchain"
      && (*swap_shot)["width"].get<double>() == 64.0
      && (*swap_shot)["height"].get<double>() == 48.0
      && png_header_matches(swap_path, 64, 48),
    "render/screenshot captures the headless final frame"
  );
  const auto mid_shot = remote->call(
    "render/screenshot",
    hierro::IpcJson {
      { "path", mid_path.string() },
      { "image", "test.mid" },
    }
  );
  test::check(
    mid_shot && (*mid_shot)["image"].get<std::string>() == "test.mid"
      && png_header_matches(mid_path, 64, 48),
    "render/screenshot captures an intermediate LDR target"
  );
  const auto hdr_shot = remote->call(
    "render/screenshot",
    hierro::IpcJson {
      { "path", hdr_path.string() },
      { "image", "test.hdr" },
    }
  );
  test::check(
    hdr_shot && (*hdr_shot)["image"].get<std::string>() == "test.hdr"
      && png_header_matches(hdr_path, 64, 48),
    "render/screenshot tone-maps an intermediate HDR target"
  );
  const auto r8_shot = remote->call(
    "render/screenshot",
    hierro::IpcJson { { "path", r8_path.string() }, { "image", "test.r8" } }
  );
  const auto rg8_shot = remote->call(
    "render/screenshot",
    hierro::IpcJson { { "path", rg8_path.string() }, { "image", "test.rg8" } }
  );
  const auto rg16_shot = remote->call(
    "render/screenshot",
    hierro::IpcJson { { "path", rg16_path.string() }, { "image", "test.rg16" } }
  );
  test::check(
    r8_shot && rg8_shot && rg16_shot
      && png_header_matches(r8_path, 64, 48)
      && png_header_matches(rg8_path, 64, 48)
      && png_header_matches(rg16_path, 64, 48),
    "render/screenshot expands 1/2-channel LDR and HDR intermediate targets"
  );

  const auto reload = remote->call("render/reload_shaders");
  const auto reload_force = remote->call(
    "render/reload_shaders",
    hierro::IpcJson { { "force", true } }
  );
  const auto bad_reload = remote->call(
    "render/reload_shaders",
    hierro::IpcJson { { "force", "yes" } }
  );
  const auto* reload_status = app.world().try_resource<hierro::ShaderHotReloadStatus>();
  bool reload_ok = reload && reload_force && (*reload)["ok"].get<bool>()
    && (*reload_force)["ok"].get<bool>()
    && (*reload)["reloaded"].is_number() && (*reload)["failed"].is_number()
    && (*reload)["last_error"].is_string();
  if (reload_ok && reload_status) {
    reload_ok = reload_status->last_reloaded_count
        == static_cast<uint32_t>((*reload_force)["reloaded"].get<double>())
      && reload_status->last_failed_count
        == static_cast<uint32_t>((*reload_force)["failed"].get<double>())
      && reload_status->last_error == (*reload_force)["last_error"].get<std::string>();
  }
  test::check(
    reload_ok && !bad_reload && bad_reload.error().code == hierro::Code::InvalidArgument,
    "render/reload_shaders reloads and updates ShaderHotReloadStatus"
  );

  const auto benchmark = remote->call(
    "render/benchmark",
    hierro::IpcJson {
      { "warmup", 2 },
      { "frames", 4 },
    }
  );
  bool benchmark_shape_ok = false;
  if (benchmark) {
    const auto* gpu_stats = hierro::ipc_json::member(*benchmark, "gpu_frame_ms");
    const auto* total_stats = hierro::ipc_json::member(*benchmark, "total_gpu_ms");
    const auto* passes = hierro::ipc_json::member(*benchmark, "passes");
    const auto has_summary = [](const hierro::IpcJson* value) {
      if (!value || !value->is_object()) {
        return false;
      }
      return value->contains("mean") && value->contains("median") && value->contains("p95")
        && value->contains("min") && value->contains("max");
    };
    benchmark_shape_ok =
      (*benchmark)["warmup"].get<double>() == 2.0
      && (*benchmark)["frames"].get<double>() == 4.0
      && (*benchmark)["headless"].get<bool>()
      && has_summary(gpu_stats) && has_summary(total_stats)
      && passes && passes->is_array() && !passes->get<hierro::IpcJson::array_t>().empty();
    if (benchmark_shape_ok) {
      const auto& pass = passes->get<hierro::IpcJson::array_t>().front();
      benchmark_shape_ok = pass.is_object() && pass.contains("name")
        && pass["mean_ms"].is_number() && pass["median_ms"].is_number()
        && pass["p95_ms"].is_number();
    }
  }
  test::check(benchmark_shape_ok, "render/benchmark returns frame and pass summaries");
  const auto bad_warmup = remote->call(
    "render/benchmark",
    hierro::IpcJson { { "warmup", 501 } }
  );
  const auto bad_frames_low = remote->call(
    "render/benchmark",
    hierro::IpcJson { { "frames", 0 } }
  );
  const auto bad_frames_high = remote->call(
    "render/benchmark",
    hierro::IpcJson { { "frames", 1001 } }
  );
  test::check(
    !bad_warmup && bad_warmup.error().code == hierro::Code::InvalidArgument
      && !bad_frames_low && bad_frames_low.error().code == hierro::Code::InvalidArgument
      && !bad_frames_high && bad_frames_high.error().code == hierro::Code::InvalidArgument,
    "render/benchmark rejects out-of-range parameters"
  );

  const auto quit = remote->call("app/quit");
  const auto* exits = app.world().try_resource<hierro::Events<hierro::AppExit>>();
  test::check(
    quit && (*quit)["ok"].get<bool>() && exits && !exits->empty(),
    "app/quit sends AppExit"
  );
  for (const auto& path : { swap_path, mid_path, hdr_path, r8_path, rg8_path, rg16_path }) {
    std::filesystem::remove(path, remove_error);
  }
  return hierro::Ok();
}

hierro::Status run_scene_remote_autoregistration() {
  hierro::App app;
  app.add_plugin<hierro::RemotePlugin>(hierro::RemoteConfig { .enabled = false });
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 });
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::TimePlugin>();
  app.add_plugin<hierro::FreeCameraPlugin>();
  auto& asset_server = app.world().ensure_resource<hierro::AssetServer>();
  asset_server.add_root(std::filesystem::path(HIERRO_EXAMPLE_ASSETS_DIR));
  HIERRO_RETURN_IF_ERROR(app.finish());
  asset_server.register_loader<hierro::EnvironmentMapAsset>(
    { ".hdr" },
    [](const std::filesystem::path& path) -> hierro::StatusOr<hierro::EnvironmentMapAsset> {
      hierro::EnvironmentMapAsset asset;
      asset.path = path;
      return asset;
    }
  );
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
  auto* remote = app.world().try_resource<hierro::RemoteServer>();
  if (!remote) {
    test::check(false, "scene remote autoregistration has RemoteServer");
    return hierro::Ok();
  }
  auto& world = app.world();
  const auto names = remote->registry().component_names();
  const auto has_component = [&](std::string_view name) {
    return std::find(names.begin(), names.end(), name) != names.end();
  };
  test::check(
    has_component("Transform") && has_component("AmbientOcclusion")
      && has_component("ContactShadows") && has_component("ScreenSpaceReflections")
      && has_component("ScreenSpaceGi") && has_component("TemporalAntiAliasing")
      && has_component("Bloom") && has_component("Skybox") && has_component("SceneRoot")
      && has_component("EnvironmentMap") && has_component("FreeCamera"),
    "ScenePlugin auto-registers core scene components including serialization hooks"
  );
  const auto low = remote->call(
    "render/set_quality",
    hierro::IpcJson { { "preset", "low" } }
  );
  const auto medium = remote->call(
    "render/set_quality",
    hierro::IpcJson { { "preset", "MEDIUM" } }
  );
  const auto invalid = remote->call(
    "render/set_quality",
    hierro::IpcJson { { "preset", "ultra" } }
  );
  const auto* quality_state = app.world().try_resource<hierro::RenderQualityState>();
  test::check(
    low && medium && (*low)["preset"].get<std::string>() == "low"
      && (*medium)["preset"].get<std::string>() == "medium"
      && quality_state && quality_state->preset == hierro::RenderQuality::Medium
      && !invalid && invalid.error().code == hierro::Code::InvalidArgument,
    "ScenePlugin auto-registers render/set_quality"
  );

  const auto scene_root_spawn = remote->call(
    "world/spawn",
    hierro::IpcJson {
      { "components",
        hierro::IpcJson {
          { "SceneRoot",
            hierro::IpcJson {
              { "path", "sponza/Sponza.gltf" },
              { "sync", true },
              { "spawn_lights", false },
              { "spawn_cameras", true },
              { "activate_cameras", true },
            } },
        } },
    }
  );
  const bool scene_root_spawned =
    scene_root_spawn && (*scene_root_spawn)["entity"].is_number();
  test::check(
    scene_root_spawned,
    "SceneRoot custom ComponentOps accepts declarative JSON fields"
  );
  if (scene_root_spawned) {
    const auto scene_root_id = static_cast<uint32_t>(
      (*scene_root_spawn)["entity"].get<double>()
    );
    const auto scene_root_entity = static_cast<entt::entity>(scene_root_id);
    const auto& root = world.registry().get<hierro::SceneRoot>(scene_root_entity);
    const auto root_get = remote->call(
      "world/get",
      hierro::IpcJson {
        { "entity", hierro::IpcJson(scene_root_id) },
        { "components", hierro::IpcJson { "SceneRoot" } },
      }
    );
    bool root_json_ok = root_get && root_get->is_object();
    if (root_json_ok) {
      const auto& root_json = (*root_get)["components"]["SceneRoot"];
      const auto* object = root_json.get_if<hierro::IpcJson::object_t>();
      root_json_ok = object != nullptr && object->find("path") != object->end()
        && object->find("sync") != object->end()
        && object->find("spawn_lights") != object->end()
        && object->find("spawn_cameras") != object->end()
        && object->find("activate_cameras") != object->end()
        && object->find("state") == object->end()
        && object->find("handle") == object->end()
        && object->find("instance_root") == object->end()
        && object->find("error") == object->end()
        && root_json["path"].get<std::string>() == "sponza/Sponza.gltf"
        && root_json["sync"].get<bool>() && !root_json["spawn_lights"].get<bool>()
        && root_json["spawn_cameras"].get<bool>()
        && root_json["activate_cameras"].get<bool>();
    }
    test::check(
      root.path.generic_string() == "sponza/Sponza.gltf" && root.sync
        && !root.spawn_lights && root.spawn_cameras && root.activate_cameras
        && root.state == hierro::SceneRootState::Pending && root_json_ok,
      "SceneRoot JSON round-trips declarative fields without runtime state"
    );
    const auto root_patch = remote->call(
      "world/insert",
      hierro::IpcJson {
        { "entity", hierro::IpcJson(scene_root_id) },
        { "component", "SceneRoot" },
        { "value", hierro::IpcJson { { "sync", false }, { "activate_cameras", false } } },
      }
    );
    const auto& patched = world.registry().get<hierro::SceneRoot>(scene_root_entity);
    test::check(
      root_patch && patched.path.generic_string() == "sponza/Sponza.gltf"
        && patched.sync == false && patched.spawn_cameras && !patched.activate_cameras,
      "SceneRoot patch preserves omitted declarative fields"
    );
  }

  const auto skybox_spawn = remote->call(
    "world/spawn",
    hierro::IpcJson {
      { "components",
        hierro::IpcJson {
          { "Skybox",
            hierro::IpcJson {
              { "enabled", false },
              { "sun_disk", false },
              { "intensity", 2.5 },
              { "sun_intensity", 1.75 },
            } },
        } },
    }
  );
  const bool skybox_spawned = skybox_spawn && (*skybox_spawn)["entity"].is_number();
  if (skybox_spawned) {
    const auto id = static_cast<uint32_t>((*skybox_spawn)["entity"].get<double>());
    const auto& skybox = world.registry().get<hierro::Skybox>(static_cast<entt::entity>(id));
    const auto skybox_get = remote->call(
      "world/get",
      hierro::IpcJson {
        { "entity", hierro::IpcJson(id) },
        { "components", hierro::IpcJson { "Skybox" } },
      }
    );
    test::check(
      !skybox.enabled && !skybox.sun_disk && std::abs(skybox.intensity - 2.5f) < 0.001f
        && std::abs(skybox.sun_intensity - 1.75f) < 0.001f && skybox_get
        && (*skybox_get)["components"]["Skybox"]["intensity"].get<double>() == 2.5,
      "Skybox JSON serialization round-trips"
    );
  }

  const auto free_spawn = remote->call(
    "world/spawn",
    hierro::IpcJson {
      { "components",
        hierro::IpcJson {
          { "FreeCamera",
            hierro::IpcJson {
              { "enabled", false },
              { "move_speed", 9.0 },
              { "boost_multiplier", 3.5 },
              { "world_up", hierro::IpcJson { 0.0, 0.0, 1.0 } },
            } },
        } },
    }
  );
  const bool free_spawned = free_spawn && (*free_spawn)["entity"].is_number();
  if (free_spawned) {
    const auto id = static_cast<uint32_t>((*free_spawn)["entity"].get<double>());
    const auto entity = static_cast<entt::entity>(id);
    const auto& free = world.registry().get<hierro::FreeCamera>(entity);
    const auto free_get = remote->call(
      "world/get",
      hierro::IpcJson {
        { "entity", hierro::IpcJson(id) },
        { "components", hierro::IpcJson { "FreeCamera" } },
      }
    );
    bool free_json_ok = free_get && free_get->is_object();
    if (free_json_ok) {
      const auto& object = (*free_get)["components"]["FreeCamera"];
      const auto* fields = object.get_if<hierro::IpcJson::object_t>();
      free_json_ok = fields != nullptr && fields->find("move_speed") != fields->end()
        && fields->find("boost_multiplier") != fields->end()
        && fields->find("world_up") != fields->end()
        && fields->find("initialized") == fields->end()
        && fields->find("velocity") == fields->end()
        && fields->find("cursor_locked") == fields->end()
        && fields->find("cursor_lock_toggled") == fields->end()
        && object["move_speed"].get<double>() == 9.0
        && object["boost_multiplier"].get<double>() == 3.5
        && object["world_up"].get<hierro::IpcJson::array_t>()[2].get<double>() == 1.0;
    }
    test::check(
      !free.enabled && std::abs(free.move_speed - 9.f) < 0.001f
        && std::abs(free.boost_multiplier - 3.5f) < 0.001f
        && free.world_up == glm::vec3(0.f, 0.f, 1.f) && free_json_ok,
      "FreeCamera JSON round-trips config fields without transient runtime state"
    );
    const auto free_patch = remote->call(
      "world/insert",
      hierro::IpcJson {
        { "entity", hierro::IpcJson(id) },
        { "component", "FreeCamera" },
        { "value", hierro::IpcJson { { "enabled", true } } },
      }
    );
    test::check(
      free_patch && world.registry().get<hierro::FreeCamera>(entity).enabled
        && std::abs(world.registry().get<hierro::FreeCamera>(entity).move_speed - 9.f) < 0.001f,
      "FreeCamera patch preserves omitted config fields"
    );
  }

  const auto env_spawn = remote->call(
    "world/spawn",
    hierro::IpcJson {
      { "components",
        hierro::IpcJson {
          { "EnvironmentMap",
            hierro::IpcJson {
              { "path", "env/venice_sunset_1k.hdr" },
              { "intensity", 1.5 },
              { "rotation_radians", 0.25 },
            } },
        } },
    }
  );
  const bool env_spawned = env_spawn && (*env_spawn)["entity"].is_number();
  if (env_spawned) {
    const auto id = static_cast<uint32_t>((*env_spawn)["entity"].get<double>());
    const auto entity = static_cast<entt::entity>(id);
    const auto& environment = world.registry().get<hierro::EnvironmentMap>(entity);
    const auto env_get = remote->call(
      "world/get",
      hierro::IpcJson {
        { "entity", hierro::IpcJson(id) },
        { "components", hierro::IpcJson { "EnvironmentMap" } },
      }
    );
    const auto path = asset_server.path_of(environment.asset);
    test::check(
      environment.asset.valid() && std::abs(environment.intensity - 1.5f) < 0.001f
        && std::abs(environment.rotation_radians - 0.25f) < 0.001f
        && path == std::optional<std::string>(std::string("env/venice_sunset_1k.hdr"))
        && env_get
        && (*env_get)["components"]["EnvironmentMap"]["path"].get<std::string>()
             == "env/venice_sunset_1k.hdr"
        && (*env_get)["components"]["EnvironmentMap"]["intensity"].get<double>() == 1.5
        && (*env_get)["components"]["EnvironmentMap"]["rotation_radians"].get<double>() == 0.25,
      "EnvironmentMap JSON round-trips path, intensity, and rotation"
    );
    const auto previous_handle = environment.asset;
    const auto env_patch = remote->call(
      "world/insert",
      hierro::IpcJson {
        { "entity", hierro::IpcJson(id) },
        { "component", "EnvironmentMap" },
        { "value", hierro::IpcJson { { "intensity", 2.25 } } },
      }
    );
    const auto& patched = world.registry().get<hierro::EnvironmentMap>(entity);
    test::check(
      env_patch && patched.asset == previous_handle
        && std::abs(patched.intensity - 2.25f) < 0.001f
        && std::abs(patched.rotation_radians - 0.25f) < 0.001f,
      "EnvironmentMap intensity patch keeps the loaded asset and rotation"
    );
    for (int attempt = 0; attempt < 2000 && asset_server.stats().loading > 0; ++attempt) {
      asset_server.poll(world);
      if (asset_server.stats().loading > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
  }

  const auto demo_loaded =
    hierro::load_layered_scene(app.world(), "scenes/demo.scene.json");
  bool demo_ok = demo_loaded && demo_loaded->size() == 4;
  int demo_cameras = 0;
  int demo_lights = 0;
  int demo_roots = 0;
  bool demo_sponza = false;
  bool demo_fox = false;
  bool demo_camera_components = false;
  if (demo_ok) {
    for (const auto entity : *demo_loaded) {
      if (world.registry().all_of<hierro::Camera>(entity)) {
        ++demo_cameras;
        demo_camera_components =
          world.registry().all_of<
            hierro::Camera,
            hierro::FreeCamera,
            hierro::Bloom,
            hierro::AmbientOcclusion,
            hierro::ContactShadows,
            hierro::ScreenSpaceReflections,
            hierro::ScreenSpaceGi,
            hierro::TemporalAntiAliasing,
            hierro::Skybox,
            hierro::EnvironmentMap>(entity);
      }
      if (world.registry().all_of<hierro::DirectionalLight>(entity)) {
        ++demo_lights;
      }
      if (const auto* root = world.registry().try_get<hierro::SceneRoot>(entity); root) {
        ++demo_roots;
        demo_sponza = demo_sponza || root->path.generic_string() == "sponza/Sponza.gltf";
        demo_fox = demo_fox || root->path.generic_string() == "fox/Fox.glb";
      }
    }
  }
  test::check(
    demo_ok && demo_cameras == 1 && demo_lights == 1 && demo_roots == 2 && demo_sponza
      && demo_fox && demo_camera_components,
    "examples/assets/scenes/demo.scene.json parses and instantiates cleanly"
  );
  return hierro::Ok();
}
#endif

} // namespace

int suite_deferred_effects() {
  HIERRO_EXIT_IF_ERROR(run_external_gbuffer_effects());
  HIERRO_EXIT_IF_ERROR(run_full_deferred_hiz_effects());
  HIERRO_EXIT_IF_ERROR(run_camera_effect_opt_in());
  HIERRO_EXIT_IF_ERROR(run_deferred_aov_contract());
  HIERRO_EXIT_IF_ERROR(run_hdr_chain_wiring());
  HIERRO_EXIT_IF_ERROR(run_color_chain_resolution());
  HIERRO_EXIT_IF_ERROR(run_render_quality_presets());
#if defined(HIERRO_HAS_IPC)
  HIERRO_EXIT_IF_ERROR(run_render_scale_remote_rpc());
  HIERRO_EXIT_IF_ERROR(run_render_remote_agent_tools());
  HIERRO_EXIT_IF_ERROR(run_scene_remote_autoregistration());
#endif
  return 0;
}
