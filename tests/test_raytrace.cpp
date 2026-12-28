#include "scene_test_support.hpp"
#include "default_plugins_test_support.hpp"
using hierro::test_support::DefaultPluginsOptions;
#include "hierro/scene.hpp"

namespace {

hierro::Status run_raytrace_software() {
  constexpr uint32_t W = 32, H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("raytrace test requires RenderPlugin");
    }
    const auto target = render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    render->graph().export_image(target);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.ensure_resource<hierro::RayTraceSettings>().requested_backend =
      hierro::RayTraceBackend::Software;
    return hierro::Ok();
  });
  app.add_plugin<hierro::RayTracingScenePlugin>();
  app.add_plugin<hierro::RayTracePbrPlugin>();
  hierro::PostProcessConfig post;
  post.output_target = hierro::ImageId { 1 };
  post.enable_bloom = false;
  app.add_plugin<hierro::PostProcessPlugin>(post);
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("raytrace test requires RenderPlugin");
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto mesh,
      hierro::add_mesh(world, hierro::MeshData::cube(), "raytrace_test_cube")
    );
    auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
    hierro::StandardMaterial material;
    material.base_color = { 1.f, 0.7f, 0.2f, 1.f };
    material.roughness = 0.3f;
    material.emissive = { 4.f, 2.5f, 0.5f };
    world.spawn(
      hierro::Transform { .position = { 0.f, 0.f, 0.f } },
      hierro::MeshRenderer { mesh, materials.add(material), true }
    );
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera {}
    );
    world.spawn(
      hierro::DirectionalLight {
        .direction = { 0.f, -1.f, -0.4f },
        .color = { 1.f, 0.95f, 0.85f },
        .intensity = 3.f,
      }
    );
    return hierro::Ok();
  });
  for (uint32_t frame = 0; frame < 2; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("raytrace test lost RenderDevice");
  }
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(hierro::ImageId { 1 }));
  const size_t center = (size_t(H / 2) * readback.width + W / 2) * 4;
  const int r = readback.pixels[center];
  const int g = readback.pixels[center + 1];
  const int b = readback.pixels[center + 2];
  test::check(r + g + b > 20, "software BVH path trace produces a lit center pixel");
  test::check(
    std::isfinite(float(r)) && std::isfinite(float(g)) && std::isfinite(float(b)),
    "software BVH path trace produces finite pixels"
  );
  return hierro::Ok();
}

hierro::Status run_raytrace_renderer_conflict() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RayTracingScenePlugin>();
  app.add_plugin<hierro::ForwardPbrPlugin>();
  app.add_plugin<hierro::RayTracePbrPlugin>();
  auto result = app.finish();
  test::check(
    !result && result.error().code == hierro::Code::InvalidArgument
      && result.error().message == "a main renderer plugin is already registered",
    "RayTracePbrPlugin and ForwardPbrPlugin are mutually exclusive"
  );
  return hierro::Ok();
}

hierro::Status run_default_plugins_raytrace() {
  hierro::App app;
  DefaultPluginsOptions config;
  config.windowed = false;
  config.render = hierro::RenderConfig { 8, 8 };
  config.renderer = hierro::MainRendererMode::RayTrace;
  HIERRO_ASSIGN_OR_RETURN(auto default_builder, hierro::test_support::build_default_plugins(config));
  app.add_plugins(std::move(default_builder));
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    app.has_plugin<hierro::RayTracingScenePlugin>(),
    "DefaultPlugins expands RayTracingScenePlugin"
  );
  test::check(
    app.has_plugin<hierro::RayTracePbrPlugin>(),
    "DefaultPlugins expands RayTracePbrPlugin"
  );
  test::check(
    !app.has_plugin<hierro::CascadedShadowPlugin>() && !app.has_plugin<hierro::SkyboxPlugin>()
      && !app.has_plugin<hierro::SsrPlugin>() && !app.has_plugin<hierro::SsgiPlugin>()
      && !app.has_plugin<hierro::TaaPlugin>() && !app.has_plugin<hierro::FrustumCullingPlugin>()
      && !app.has_plugin<hierro::OcclusionCullingPlugin>()
      && !app.has_plugin<hierro::ClusteredLightPlugin>()
      && !app.has_plugin<hierro::TransparentPbrPlugin>(),
    "DefaultPlugins skips raster-only plugins for the ray-tracing renderer"
  );
  return hierro::Ok();
}

} // namespace

int suite_raytrace() {
  HIERRO_EXIT_IF_ERROR(run_raytrace_software());
  HIERRO_EXIT_IF_ERROR(run_raytrace_renderer_conflict());
  HIERRO_EXIT_IF_ERROR(run_default_plugins_raytrace());
  return 0;
}
