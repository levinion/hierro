#include "scene_test_support.hpp"
#include "default_plugins_test_support.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include "hierro/core/ecs/events.hpp"
using hierro::test_support::DefaultPluginsOptions;
#include "hierro/ui/ui_builder.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/scene.hpp"
#include "hierro/debug/debug_overlay_plugin.hpp"
#if defined(HIERRO_HAS_IPC)
  #include "hierro/ipc/remote_plugin.hpp"
  #include <unistd.h>
#endif

namespace {

struct FluentPbrMarkerPlugin final: hierro::Plugin {
  std::string_view name() const override {
    return "fluent_pbr_marker";
  }

  hierro::Status build(hierro::App&) override {
    return hierro::Ok();
  }
};

hierro::Status setup_pbr_scene(hierro::World& world) {
  world.resource<hierro::Environment>().ambient_intensity = 0.f;
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("PBR test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto mesh, hierro::add_mesh(world, hierro::MeshData::cube(), "cube"));
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();

  hierro::StandardMaterial rough_red;
  rough_red.base_color = { 0.8f, 0.05f, 0.05f, 1.f };
  rough_red.roughness = 0.9f;
  hierro::StandardMaterial metal_blue;
  metal_blue.base_color = { 0.05f, 0.15f, 0.8f, 1.f };
  metal_blue.metallic = 1.f;
  metal_blue.roughness = 0.1f;
  const auto red_handle = materials.add(rough_red);
  const auto blue_handle = materials.add(metal_blue);

  auto& registry = world.registry();
  for (auto [x, material] :
       { std::pair { -0.75f, red_handle }, std::pair { 0.75f, blue_handle } }) {
    world.spawn(
      hierro::Transform { .position = { x, 0.f, 0.f } },
      hierro::MeshRenderer { mesh, material, true }
    );
  }
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  hierro::DirectionalLight light;
  light.direction = { 0.f, 0.f, -1.f };
  light.intensity = 3.f;
  light.cast_shadows = false;
  world.spawn(light);
  (void)registry;
  return hierro::Ok();
}

hierro::Status setup_shadow_scene(hierro::World& world) {
  world.resource<hierro::Environment>().ambient_intensity = 0.f;
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("shadow test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto plane, hierro::add_mesh(world, hierro::MeshData::quad(), "plane"));
  HIERRO_ASSIGN_OR_RETURN(auto cube, hierro::add_mesh(world, hierro::MeshData::cube(), "cube"));
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial gray;
  gray.base_color = { 0.65f, 0.65f, 0.65f, 1.f };
  gray.roughness = 0.9f;
  const auto material = materials.add(gray);

  auto floor = hierro::Transform {};
  floor.position = { 0.f, -1.f, 0.f };
  floor.rotation = glm::angleAxis(glm::radians(-90.f), glm::vec3(1.f, 0.f, 0.f));
  floor.scale = { 8.f, 8.f, 8.f };
  world.spawn(floor, hierro::MeshRenderer { plane, material, true });
  world.spawn(
    hierro::Transform { .position = { 0.f, 1.f, 0.f }, .scale = { 0.8f, 0.8f, 0.8f } },
    hierro::MeshRenderer { cube, material, true }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 3.f, 5.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  hierro::DirectionalLight light;
  light.direction = { -0.4f, -1.f, -0.2f };
  light.intensity = 3.f;
  light.shadow_max_distance = 20.f;
  world.spawn(light);
  return hierro::Ok();
}

hierro::Status setup_flat_ambient(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("IBL test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto sphere, hierro::add_mesh(world, hierro::MeshData::sphere(), "ibl_sphere"));
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial dielectric;
  dielectric.base_color = { 1.f, 1.f, 1.f, 1.f };
  dielectric.metallic = 0.f;
  dielectric.roughness = 0.5f;
  world.spawn(
    hierro::Transform {},
    hierro::MeshRenderer { sphere, materials.add(dielectric), true }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  auto& environment = world.resource<hierro::Environment>();
  environment.ambient_color = { 1.f, 1.f, 1.f };
  environment.ambient_intensity = 1.f;
  hierro::DirectionalLight light;
  light.intensity = 0.f;
  light.cast_shadows = false;
  world.spawn(light);
  return hierro::Ok();
}

hierro::Status setup_point_light_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("point light test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto sphere,
    hierro::add_mesh(world, hierro::MeshData::sphere(), "point_sphere")
  );
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial material;
  material.base_color = { 0.8f, 0.8f, 0.8f, 1.f };
  material.roughness = 0.55f;
  world.spawn(hierro::Transform {}, hierro::MeshRenderer { sphere, materials.add(material), true });
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  auto& environment = world.resource<hierro::Environment>();
  environment.ambient_intensity = 0.f;
  hierro::DirectionalLight light;
  light.intensity = 0.f;
  light.cast_shadows = false;
  world.spawn(light);
  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 1.2f } },
    hierro::PointLight { .color = { 1.f, 0.04f, 0.01f }, .intensity = 15.f, .range = 8.f }
  );
  return hierro::Ok();
}

hierro::Status setup_transparent_scene(hierro::World& world) {
  world.resource<hierro::Environment>().ambient_intensity = 0.f;
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("transparent test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto cube,
    hierro::add_mesh(world, hierro::MeshData::cube(), "transparent_cube")
  );
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();

  hierro::StandardMaterial background;
  background.base_color = { 0.9f, 0.05f, 0.05f, 1.f };
  background.emissive = { 0.8f, 0.02f, 0.02f };
  background.roughness = 0.8f;
  hierro::StandardMaterial glass;
  glass.base_color = { 0.05f, 0.12f, 0.95f, 0.35f };
  glass.emissive = { 0.03f, 0.08f, 0.7f };
  glass.roughness = 0.08f;
  glass.alpha_mode = hierro::AlphaMode::Blend;
  const auto background_material = materials.add(background);
  const auto glass_material = materials.add(glass);

  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, -1.5f }, .scale = { 5.f, 5.f, 0.1f } },
    hierro::MeshRenderer { cube, background_material, true }
  );
  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 0.1f }, .scale = { 1.8f, 1.8f, 0.08f } },
    hierro::MeshRenderer { cube, glass_material, true }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 3.2f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  hierro::DirectionalLight directional;
  directional.intensity = 0.f;
  directional.cast_shadows = false;
  world.spawn(directional);

  for (uint32_t i = 0; i < 16; ++i) {
    const float angle = float(i) * 0.3926991f;
    world.spawn(
      hierro::Transform {
        .position = { std::cos(angle) * 2.f, std::sin(angle) * 1.2f, 1.5f },
      },
      hierro::PointLight {
        .color = { 1.f, 0.6f, 0.25f },
        .intensity = 8.f,
        .range = 6.f,
      }
    );
  }
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 2.5f, 2.2f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::SpotLight {
      .color = { 0.8f, 0.9f, 1.f },
      .intensity = 20.f,
      .range = 10.f,
      .inner_cone_deg = 20.f,
      .outer_cone_deg = 40.f,
    }
  );
  return hierro::Ok();
}

hierro::Status setup_skybox_scene(hierro::World& world) {
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {},
    hierro::Skybox {}
  );
  auto& environment = world.resource<hierro::Environment>();
  environment.background_color = { 0.05f, 0.10f, 0.20f };
  return hierro::Ok();
}

hierro::Status run_pbr_materials() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_system(hierro::Stage::Startup, setup_pbr_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();

  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  uint32_t red_pixels = 0;
  uint32_t blue_pixels = 0;
  for (size_t i = 0; i < readback.pixels.size(); i += 4) {
    const auto r = readback.pixels[i + 0];
    const auto b = readback.pixels[i + 2];
    if (r > 50 && r > b + 20) {
      ++red_pixels;
    }
    if (b > 50 && b > r + 20) {
      ++blue_pixels;
    }
  }
  test::check(red_pixels > 10, "rough red material renders red pixels");
  test::check(blue_pixels > 10, "metallic blue material renders blue pixels");
  return hierro::Ok();
}

hierro::Status setup_custom_material_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("custom material test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto mesh, hierro::add_mesh(world, hierro::MeshData::cube(), "custom_cube"));
  auto& materials = world.resource<hierro::Assets<hierro::UnlitMaterial>>();
  hierro::UnlitMaterial red;
  red.color = { 0.9f, 0.02f, 0.02f, 1.f };
  const auto material = materials.add(red);

  const auto visible = hierro::Transform { .scale = { 1.4f, 1.4f, 1.4f } };
  world.spawn(visible, hierro::MaterialMesh<hierro::UnlitMaterial> { mesh, material, true });
  const auto hidden_parent = world.spawn(hierro::Visibility::Hidden);
  const auto inherited_hidden =
    world.spawn(visible, hierro::MaterialMesh<hierro::UnlitMaterial> { mesh, material, true });
  world.set_parent(inherited_hidden, hidden_parent);
  world.spawn(
    visible,
    hierro::MaterialMesh<hierro::UnlitMaterial> { mesh, material, true },
    hierro::RenderLayers::layer(1)
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  hierro::DirectionalLight light;
  light.intensity = 0.f;
  light.cast_shadows = false;
  world.spawn(light);
  return hierro::Ok();
}

hierro::Status run_custom_material() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_plugin<hierro::MaterialPlugin<hierro::UnlitMaterial>>();
  app.add_system(hierro::Stage::Startup, setup_custom_material_scene);
  HIERRO_RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  const auto& extracted =
    app.world().resource<hierro::ExtractedMaterialDraws<hierro::UnlitMaterial>>();
  test::check(
    extracted.items.size() == 1,
    "MaterialPlugin extraction skips hidden and non-matching RenderLayers meshes"
  );
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  uint32_t red_pixels = 0;
  for (size_t i = 0; i + 3 < readback.pixels.size(); i += 4) {
    if (
      readback.pixels[i] > 40 && readback.pixels[i] > readback.pixels[i + 1] + 10
      && readback.pixels[i] > readback.pixels[i + 2] + 10
    ) {
      ++red_pixels;
    }
  }
  test::check(red_pixels > 10, "MaterialPlugin renders its custom material pass");

  auto& registry = app.world().registry();
  const auto cameras = registry.view<hierro::Camera>();
  test::check(!cameras.empty(), "custom material scene has a camera");
  if (!cameras.empty()) {
    const auto camera_entity = *cameras.begin();
    registry.get<hierro::Camera>(camera_entity).layers = hierro::RenderLayers::layer(1);
    HIERRO_RETURN_IF_ERROR(app.update());
    const auto& filtered =
      app.world().resource<hierro::ExtractedMaterialDraws<hierro::UnlitMaterial>>();
    test::check(
      filtered.items.size() == 1,
      "an entity without RenderLayers defaults to layer 0 and is filtered by a layer-1 camera"
    );
  }
  return hierro::Ok();
}

hierro::Status run_debug_registration_and_presets() {
  {
    hierro::App app;
    auto builder = hierro::DefaultPlugins {}
                     .disable<hierro::WindowPlugin>()
                     .disable<hierro::UiRenderPlugin>()
                     .disable<hierro::DebugOverlayPlugin>()
                     .set<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 });
    app.add_plugins(std::move(builder));
    HIERRO_RETURN_IF_ERROR(app.finish());
    HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
    test::check(
      !app.world().has_resource<hierro::DebugPanelRegistry>(),
      "plugins do not create DebugPanelRegistry without DebugOverlayPlugin"
    );
  }

#if HIERRO_ENABLE_DEBUG_TOOLS
  {
    hierro::App occlusion_app;
    hierro::PbrConfig pbr;
    pbr.renderer = hierro::MainRendererMode::Forward;
    pbr.occlusion = hierro::OcclusionCullingMode::HardwareQuery;
    auto builder = hierro::DefaultPlugins {}
                     .disable<hierro::WindowPlugin>()
                     .set<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 })
                     .set<hierro::PbrPlugin>(pbr);
    occlusion_app.add_plugins(std::move(builder));
    HIERRO_RETURN_IF_ERROR(occlusion_app.finish());
    HIERRO_RETURN_IF_ERROR(
      occlusion_app.schedule().run_stage(hierro::Stage::Startup, occlusion_app.world())
    );
    auto* occlusion_registry = occlusion_app.world().try_resource<hierro::DebugPanelRegistry>();
    const bool has_occlusion_panel = occlusion_registry
      && std::any_of(occlusion_registry->panels().begin(),
                     occlusion_registry->panels().end(),
                     [](const hierro::DebugPanelEntry& entry) {
                       return entry.title == "Occlusion Culling";
                     });
    test::check(has_occlusion_panel, "OcclusionCullingPlugin registers its debug panel");
  }
#endif

  hierro::App app;
  hierro::PbrConfig pbr;
  pbr.renderer = hierro::MainRendererMode::Deferred;
  pbr.occlusion = hierro::OcclusionCullingMode::HiZ;
  auto builder = hierro::DefaultPlugins {}
                   .disable<hierro::WindowPlugin>()
                   .set<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 })
                   .set<hierro::PbrPlugin>(pbr);
  app.add_plugins(std::move(builder));
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
#if HIERRO_ENABLE_DEBUG_TOOLS
  auto* registry = app.world().try_resource<hierro::DebugPanelRegistry>();
  test::check(registry != nullptr, "DebugOverlayPlugin creates DebugPanelRegistry");
  if (registry) {
    const auto has_panel = [registry](std::string_view title) {
      return std::any_of(
        registry->panels().begin(),
        registry->panels().end(),
        [title](const hierro::DebugPanelEntry& entry) { return entry.title == title; }
      );
    };
    test::check(has_panel("Camera & Environment"), "ScenePlugin registers its debug panel");
    test::check(has_panel("Quality Preset"), "ScenePlugin registers its quality preset panel");
    test::check(has_panel("Asset Server"), "AssetPlugin registers its debug panel");
    test::check(has_panel("Frustum Culling"), "FrustumCullingPlugin registers its debug panel");
    test::check(has_panel("Hi-Z Culling"), "HiZCullingPlugin registers its debug panel");
    test::check(has_panel("Cascaded Shadows"), "CascadedShadowPlugin registers its debug panel");
    test::check(has_panel("Clustered Lights"), "ClusteredLightPlugin registers its debug panel");
    test::check(has_panel("Skybox"), "SkyboxPlugin registers its debug panel");
    test::check(has_panel("Transparent Objects"), "TransparentPbrPlugin registers its debug panel");
    test::check(has_panel("Effects 3D"), "Effects3dPlugin registers its debug panel");
    test::check(has_panel("Post-Processing"), "PostProcessPlugin registers its debug panel");
    test::check(has_panel("Anti-Aliasing (TAA)"), "TaaPlugin registers its debug panel");
    test::check(has_panel("SSR"), "SsrPlugin registers its debug panel");
    test::check(has_panel("SSGI"), "SsgiPlugin registers its debug panel");
    test::check(has_panel("Ambient Occlusion"), "GtaoPlugin registers its debug panel");
    test::check(has_panel("Contact Shadows"), "ContactShadowsPlugin registers its debug panel");
    test::check(has_panel("Animation"), "AnimationPlugin registers its debug panel");
    test::check(has_panel("Picking & Entity"), "PickingPlugin registers its debug panel");
  }
#endif

  hierro::CascadedShadowSettings shadows;
  hierro::apply_preset(shadows, hierro::ShadowPreset::Off);
  test::check(!shadows.enabled, "ShadowPreset::Off disables shadows");
  hierro::apply_preset(shadows, hierro::ShadowPreset::High);
  test::check(
    shadows.enabled && shadows.cascade_count == 4,
    "ShadowPreset::High restores four cascades"
  );

  hierro::PostProcess post;
  test::check(
    post.enabled && post.exposure == 1.f && post.radial_blur_strength == 0.f
      && post.vignette_strength == 0.f,
    "PostProcess camera defaults preserve standard exposure with zero-cost effects"
  );
  hierro::TemporalAntiAliasing taa;
  test::check(taa.enabled && taa.history_weight == 0.9f, "TAA camera defaults are balanced");
  hierro::ScreenSpaceReflections ssr;
  test::check(ssr.enabled && ssr.max_steps == 16, "SSR camera defaults are valid");
  hierro::ScreenSpaceGi ssgi;
  test::check(ssgi.enabled && ssgi.max_steps == 12, "SSGI camera defaults are valid");
  hierro::Skybox skybox;
  test::check(skybox.enabled && skybox.sun_disk, "Skybox camera defaults render the sun disk");

  hierro::RayTraceSettings ray;
  hierro::apply_preset(ray, hierro::RayTracePreset::Draft);
  test::check(ray.max_bounces == 1 && ray.samples_per_pixel == 1, "RT draft preset is cheap");
  hierro::apply_preset(ray, hierro::RayTracePreset::Quality);
  test::check(
    ray.max_bounces == 4 && ray.samples_per_pixel == 2,
    "RT quality preset raises bounces and samples"
  );
  return hierro::Ok();
}

hierro::Status run_configured_plugins() {
#if HIERRO_ENABLE_DEBUG_TOOLS
  {
    hierro::App occlusion_app;
    hierro::PbrConfig pbr;
    pbr.renderer = hierro::MainRendererMode::Forward;
    pbr.occlusion = hierro::OcclusionCullingMode::HardwareQuery;
    auto builder = hierro::DefaultPlugins {}
                     .disable<hierro::WindowPlugin>()
                     .set<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 })
                     .set<hierro::PbrPlugin>(pbr);
    occlusion_app.add_plugins(std::move(builder));
    HIERRO_RETURN_IF_ERROR(occlusion_app.finish());
    HIERRO_RETURN_IF_ERROR(
      occlusion_app.schedule().run_stage(hierro::Stage::Startup, occlusion_app.world())
    );
    auto* occlusion_registry = occlusion_app.world().try_resource<hierro::DebugPanelRegistry>();
    const bool has_occlusion_panel = occlusion_registry
      && std::any_of(occlusion_registry->panels().begin(),
                     occlusion_registry->panels().end(),
                     [](const hierro::DebugPanelEntry& entry) {
                       return entry.title == "Occlusion Culling";
                     });
    test::check(has_occlusion_panel, "OcclusionCullingPlugin registers its debug panel");
  }
#endif

  hierro::App app;
  hierro::PbrConfig pbr;
  pbr.renderer = hierro::MainRendererMode::Deferred;
  pbr.occlusion = hierro::OcclusionCullingMode::HiZ;
  auto builder = hierro::DefaultPlugins {}
                   .disable<hierro::WindowPlugin>()
                   .set<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 })
                   .set<hierro::PbrPlugin>(pbr);
  app.add_plugins(std::move(builder));
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    !app.has_plugin<hierro::WindowPlugin>() && app.has_plugin<hierro::DeferredPbrPlugin>()
      && app.has_plugin<hierro::TaaPlugin>() && app.has_plugin<hierro::HiZPlugin>()
      && app.has_plugin<hierro::HiZCullingPlugin>() && app.has_plugin<hierro::SsrPlugin>()
      && app.has_plugin<hierro::SsgiPlugin>() && app.has_plugin<hierro::GtaoPlugin>()
      && app.has_plugin<hierro::ContactShadowsPlugin>(),
    "DefaultPlugins assembles mutually compatible optional plugins"
  );
  test::check(
    !app.has_plugin<hierro::OcclusionCullingPlugin>(),
    "DefaultPlugins honors the occlusion configuration"
  );
  const auto camera = app.world().spawn(
    hierro::Transform::from_xyz(0.f, 0.f, 3.f),
    hierro::GlobalTransform {},
    hierro::Camera::perspective(),
    hierro::Bloom { .enabled = true, .intensity = 0.2f, .threshold = 2.f },
    hierro::PostProcess { .exposure = 1.3f, .vignette_strength = 0.4f },
    hierro::AmbientOcclusion {},
    hierro::ContactShadows {},
    hierro::ScreenSpaceReflections { .enabled = false },
    hierro::ScreenSpaceGi { .enabled = false },
    hierro::TemporalAntiAliasing { .enabled = false },
    hierro::Skybox { .enabled = false }
  );
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("camera-first test requires RenderDevice");
  }
  const auto pass_enabled = [&](hierro::PassId id) {
    auto* pass = render->graph().pass(id);
    return pass && pass->enabled();
  };
  const auto pass_enabled_by_name = [&](std::string_view name) {
    for (const auto& info : render->graph().pass_infos()) {
      if (info.name == name) {
        auto* pass = render->graph().pass(info.id);
        return pass && pass->enabled();
      }
    }
    return false;
  };
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::RenderExtract, app.world()));
  const auto& targets = app.world().resource<hierro::SceneTargets>();
  test::check(pass_enabled_by_name("gtao"), "camera component enables GTAO pass");
  test::check(pass_enabled_by_name("gtao_blur"), "camera component enables GTAO blur pass");
  test::check(
    pass_enabled_by_name("contact_shadows"),
    "camera component enables contact shadows pass"
  );
  test::check(
    pass_enabled_by_name("bloom_prefilter"),
    "camera component enables bloom pass"
  );
  test::check(
    !pass_enabled_by_name("ssr_trace") && !pass_enabled_by_name("ssgi_trace")
      && !pass_enabled_by_name("taa_resolve") && !pass_enabled(targets.skybox_pass),
    "disabled camera components keep their passes disabled"
  );
  const auto& post = app.world().registry().get<hierro::PostProcess>(camera);
  test::check(
    std::abs(post.exposure - 1.3f) < 0.001f && std::abs(post.vignette_strength - 0.4f) < 0.001f,
    "PostProcess camera component is the unmodified runtime source of truth"
  );

  auto& registry = app.world().registry();
  registry.get<hierro::AmbientOcclusion>(camera).enabled = false;
  registry.get<hierro::ContactShadows>(camera).enabled = false;
  registry.get<hierro::Bloom>(camera).enabled = false;
  registry.get<hierro::ScreenSpaceReflections>(camera).enabled = true;
  registry.get<hierro::ScreenSpaceGi>(camera).enabled = true;
  registry.get<hierro::TemporalAntiAliasing>(camera).enabled = true;
  registry.get<hierro::Skybox>(camera).enabled = true;
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::RenderExtract, app.world()));
  test::check(
    !pass_enabled_by_name("gtao") && !pass_enabled_by_name("gtao_blur")
      && !pass_enabled_by_name("contact_shadows")
      && !pass_enabled_by_name("bloom_prefilter"),
    "disabling camera components disables their passes without stale settings"
  );
  test::check(
    pass_enabled_by_name("ssr_trace"),
    "enabled SSR component enables trace pass"
  );
  test::check(
    pass_enabled_by_name("ssgi_trace"),
    "enabled SSGI component enables trace pass"
  );
  test::check(
    pass_enabled_by_name("taa_resolve"),
    "enabled TAA component enables resolve pass"
  );
  test::check(pass_enabled(targets.skybox_pass), "enabled Skybox component enables sky pass");

  const auto pbr_children = hierro::PbrPlugin::build_group(
    hierro::PbrConfig { .renderer = hierro::MainRendererMode::Deferred }
  );
  test::check(
    pbr_children.contains<hierro::GtaoPlugin>()
      && pbr_children.contains<hierro::ContactShadowsPlugin>()
      && pbr_children.contains<hierro::SsrPlugin>() && pbr_children.contains<hierro::SsgiPlugin>()
      && pbr_children.contains<hierro::TaaPlugin>(),
    "PbrPlugin registers screen-space effects for camera-component opt-in"
  );

  const auto msaa_children =
    hierro::PbrPlugin::build_group(hierro::PbrConfig { .msaa = hierro::SampleCount::e4 });
  test::check(
    !msaa_children.contains<hierro::SsrPlugin>() && !msaa_children.contains<hierro::SsgiPlugin>()
      && !msaa_children.contains<hierro::TaaPlugin>(),
    "PbrPlugin skips temporal and screen-space effects for MSAA"
  );
  return hierro::Ok();
}

hierro::Status run_shadow_map_layers(uint32_t cascade_count);

hierro::Status run_shadow_map() {
  HIERRO_RETURN_IF_ERROR(run_shadow_map_layers(1));
  HIERRO_RETURN_IF_ERROR(run_shadow_map_layers(4));
  return hierro::Ok();
}

hierro::Status run_shadow_map_layers(uint32_t cascade_count) {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color, true, false, 512, cascade_count);
  app.add_system(hierro::Stage::Startup, setup_shadow_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto shadowed, render->get_renderer().readback_image(color));

  app.world().registry().view<hierro::DirectionalLight>().each([](hierro::DirectionalLight& light) {
    light.cast_shadows = false;
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto lit, render->get_renderer().readback_image(color));

  int max_drop = 0;
  size_t lit_pixels = 0;
  for (size_t i = 0; i < shadowed.pixels.size() && i + 2 < lit.pixels.size(); i += 4) {
    const int shadow_luma = shadowed.pixels[i] + shadowed.pixels[i + 1] + shadowed.pixels[i + 2];
    const int lit_luma = lit.pixels[i] + lit.pixels[i + 1] + lit.pixels[i + 2];
    max_drop = std::max(max_drop, lit_luma - shadow_luma);
    if (lit_luma > 120) {
      ++lit_pixels;
    }
  }
  test::check(
    lit_pixels > 10,
    cascade_count == 1 ? "shadow test has a lit ground region"
                       : "cascaded shadow test has a lit ground region"
  );
  test::check(
    max_drop > 20,
    cascade_count == 1 ? "shadow map darkens the occluded ground region"
                       : "cascaded shadow maps darken the occluded ground region"
  );
  return hierro::Ok();
}

hierro::Status run_forward_pbr_plugin() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });

  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "Forward PBR test has RenderDevice");

  auto& state = app.world().resource<MeshPluginState>();
  test::check(
    app.world().registry().all_of<hierro::GlobalTransform>(state.entity),
    "world.spawn(Transform, MeshRenderer) auto-completes GlobalTransform"
  );
  const auto explicit_transform =
    app.world().spawn(hierro::Transform::from_xyz(4.f, 5.f, 6.f), hierro::MeshRenderer {});
  test::check(
    app.world().registry().all_of<hierro::GlobalTransform, hierro::Visibility,
                                  hierro::InheritedVisibility>(explicit_transform),
    "MeshRenderer transitively requires Transform -> GlobalTransform and Visibility"
  );
  test::check(
    app.world().registry().get<hierro::Transform>(explicit_transform).position
      == glm::vec3(4.f, 5.f, 6.f),
    "transitive requirements preserve explicitly supplied Transform values"
  );
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  const auto pixel = [&readback](uint32_t x, uint32_t y, uint32_t channel) {
    return readback.pixels[(size_t(y) * readback.width + x) * 4 + channel];
  };
  const bool left_red = pixel(18, 32, 0) > 140 && pixel(18, 32, 1) < 80;
  const bool right_green = pixel(46, 32, 1) > 140 && pixel(46, 32, 0) < 80;
  test::check(left_red, "Forward PBR renders the left scene draw");
  test::check(right_green, "Forward PBR renders the right scene draw");
  return hierro::Ok();
}

hierro::Status run_runtime_toggles() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color, true);
  app.add_plugin<hierro::FrustumCullingPlugin>();
  app.add_plugin<hierro::ClusteredLightPlugin>();
  app.add_plugin<hierro::SkyboxPlugin>();
  app.add_plugin<hierro::TransparentPbrPlugin>();
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  app.world().resource<hierro::FrustumCullingSettings>().enabled = false;
  app.world().resource<hierro::CascadedShadowSettings>().enabled = false;
  app.world().resource<hierro::ClusteredLightSettings>().enabled = false;
  {
    auto view = app.world().registry().view<hierro::Camera>();
    if (!view.empty()) {
      app.world().registry().emplace_or_replace<hierro::Skybox>(
        *view.begin(),
        hierro::Skybox { .enabled = false }
      );
    }
  }
  app.world().resource<hierro::TransparentPbrSettings>().enabled = false;
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  bool non_black = false;
  for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
    non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
      || readback.pixels[i + 2] != 0;
  }
  test::check(non_black, "disabled runtime toggles leave the render path functional");
  return hierro::Ok();
}

hierro::Status run_flat_ambient() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_system(hierro::Stage::Startup, setup_flat_ambient);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();

  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  const size_t center = (size_t(32) * readback.width + 32) * 4;
  const int luma = int(readback.pixels[center]) + int(readback.pixels[center + 1])
    + int(readback.pixels[center + 2]);
  test::check(luma > 30, "dielectric sphere receives flat diffuse ambient lighting");
  return hierro::Ok();
}

hierro::Status run_point_light() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_system(hierro::Stage::Startup, setup_point_light_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();

  HIERRO_ASSIGN_OR_RETURN(auto lit, render->get_renderer().readback_image(color));
  app.world().registry().view<hierro::PointLight>().each([](hierro::PointLight& light) {
    light.intensity = 0.f;
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto dark, render->get_renderer().readback_image(color));

  const size_t center = (size_t(32) * lit.width + 32) * 4;
  const int lit_r = int(lit.pixels[center]);
  const int lit_g = int(lit.pixels[center + 1]);
  const int lit_b = int(lit.pixels[center + 2]);
  const int lit_luma = lit_r + lit_g + lit_b;
  const int dark_luma =
    int(dark.pixels[center]) + int(dark.pixels[center + 1]) + int(dark.pixels[center + 2]);
  test::check(lit_r > lit_g + 20 && lit_r > lit_b + 20, "point light tints the mesh red");
  test::check(lit_luma > dark_luma + 20, "point light brightens the mesh");
  return hierro::Ok();
}

hierro::Status run_skybox() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color, false, true);
  app.add_system(hierro::Stage::Startup, setup_skybox_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();

  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  const auto sample = [&readback](uint32_t x, uint32_t y) {
    const size_t index = (size_t(y) * readback.width + x) * 4;
    return int(readback.pixels[index]) + int(readback.pixels[index + 1])
      + int(readback.pixels[index + 2]);
  };
  const int top = sample(32, 4);
  const int bottom = sample(32, H - 5);
  test::check(top > 15, "skybox renders a non-black background");
  test::check(std::abs(top - bottom) <= 2, "skybox renders a flat background color");
  return hierro::Ok();
}

hierro::Status run_secondary_camera_and_graph_ui() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { W, H, hierro::Format::eR8G8B8A8Unorm }
  );
  const auto color = add_test_color_target(app);
  app.add_system(hierro::Stage::Startup, [color](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("secondary camera test requires RenderPlugin");
    }
    render->graph().export_image(color);
    auto& environment = world.resource<hierro::Environment>();
    environment.ambient_intensity = 0.f;
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  forward.hdr_target = false;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  hierro::SecondaryCameraConfig secondary;
  secondary.targets.push_back(
    hierro::SecondaryCameraTargetSpec {
      .image_name = "camera.pip",
      .extent = { 32, 32 },
      .format = hierro::Format::eR8G8B8A8Srgb,
      .draw_skybox = true,
    }
  );
  app.add_plugin<hierro::SecondaryCameraPlugin>(secondary);
  hierro::UiRenderConfig ui_config;
  ui_config.target = color;
  app.add_plugin<hierro::UiRenderPlugin>(ui_config);
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("secondary camera test requires RenderPlugin");
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto mesh,
      hierro::add_mesh(world, hierro::MeshData::cube(), "secondary_camera_cube")
    );
    auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
    hierro::StandardMaterial material;
    material.base_color = { 0.9f, 0.02f, 0.02f, 1.f };
    material.emissive = { 2.f, 0.0f, 0.0f };
    const auto material_handle = materials.add(material);
    world.spawn(
      hierro::Transform { .position = { 8.f, 0.f, 0.f }, .scale = { 2.f, 2.f, 2.f } },
      hierro::RenderLayers::layer(1),
      hierro::MeshRenderer { mesh, material_handle, true }
    );
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f }),
      hierro::Camera {}
    );
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 8.f, 0.f, 0.f }),
      hierro::Camera {
        .fov_y_deg = 45.f,
        .near_plane = 0.1f,
        .far_plane = 100.f,
        .active = true,
        .order = 1,
        .target =
          hierro::CameraTarget {
            .kind = hierro::CameraTargetKind::Image,
            .image_name = "camera.pip",
            .extent = { 32, 32 },
            .format = hierro::Format::eR8G8B8A8Srgb,
          },
        .clear_color = { 0.f, 0.f, 0.f, 1.f },
        .layers = hierro::RenderLayers::layer(1),
      },
      hierro::Skybox {}
    );
    hierro::DirectionalLight light;
    light.intensity = 0.f;
    light.cast_shadows = false;
    world.spawn(light);
    return hierro::Ok();
  });
  app.add_system(hierro::Stage::Update, [](hierro::World& world) {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return;
    }
    const auto& secondary_targets = world.resource<hierro::SecondaryCameraTargets>();
    if (
      secondary_targets.targets.empty()
      || secondary_targets.targets.front().color == hierro::ImageId{}
    ) {
      return;
    }
    hierro::UiBuilder builder(hierro::ui_layer::kOverlay);
    builder.add_graph_image(
      hierro::UiRect { 16, 16, 32, 32 },
      secondary_targets.targets.front().color,
      glm::vec4(4.f),
      0xffffffffu
    );
    if (auto* queue = world.try_resource<hierro::UiDrawQueue>(); queue) {
      builder.submit(*queue);
    }
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto main_readback, render->get_renderer().readback_image(color));
  const auto& secondary_targets = app.world().resource<hierro::SecondaryCameraTargets>();
  test::check(
    !secondary_targets.targets.empty()
      && secondary_targets.targets.front().color != hierro::ImageId{},
    "secondary camera publishes its typed render target"
  );
  const auto pip_image = secondary_targets.targets.front().color;
  HIERRO_ASSIGN_OR_RETURN(auto pip_readback, render->get_renderer().readback_image(pip_image));
  uint32_t pip_red = 0;
  for (size_t i = 0; i + 3 < pip_readback.pixels.size(); i += 4) {
    if (pip_readback.pixels[i] > 20 && pip_readback.pixels[i] > pip_readback.pixels[i + 2] + 10) {
      ++pip_red;
    }
  }
  test::check(pip_red > 0, "secondary camera renders a scene object visible only to it");
  uint32_t main_red_outside_pip = 0;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      if (x >= 16 && x < 48 && y >= 16 && y < 48) {
        continue;
      }
      const size_t i = (size_t(y) * W + x) * 4;
      if (
        main_readback.pixels[i] > 20 && main_readback.pixels[i] > main_readback.pixels[i + 2] + 10
      ) {
        ++main_red_outside_pip;
      }
    }
  }
  test::check(main_red_outside_pip == 0, "primary camera does not see the secondary-only object");
  bool pip_region_nonempty = false;
  for (uint32_t y = 18; y < 46; ++y) {
    for (uint32_t x = 18; x < 46; ++x) {
      const size_t i = (size_t(y) * W + x) * 4;
      pip_region_nonempty = pip_region_nonempty || main_readback.pixels[i] > 10;
    }
  }
  test::check(
    pip_region_nonempty,
    "UiBuilder::add_graph_image displays the offscreen camera image"
  );
  return hierro::Ok();
}

hierro::Status run_default_plugins_headless() {
  hierro::App app;
  DefaultPluginsOptions config;
  config.windowed = false;
  config.render = hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm };
  HIERRO_ASSIGN_OR_RETURN(auto default_builder, hierro::test_support::build_default_plugins(config));
  app.add_plugins(std::move(default_builder));
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    !app.world().has_resource<hierro::Window>(),
    "headless DefaultPlugins omits WindowPlugin"
  );
  test::check(app.has_plugin<hierro::TimePlugin>(), "DefaultPlugins group expands TimePlugin");
  test::check(app.has_plugin<hierro::AssetPlugin>(), "DefaultPlugins group expands AssetPlugin");
  test::check(app.has_plugin<hierro::ScenePlugin>(), "DefaultPlugins group expands ScenePlugin");
  test::check(
    app.has_plugin<hierro::CascadedShadowPlugin>(),
    "DefaultPlugins group expands CascadedShadowPlugin"
  );
  test::check(
    app.has_plugin<hierro::FrustumCullingPlugin>(),
    "DefaultPlugins group expands FrustumCullingPlugin"
  );
  test::check(
    app.has_plugin<hierro::OcclusionCullingPlugin>(),
    "DefaultPlugins group expands OcclusionCullingPlugin"
  );
  test::check(
    app.has_plugin<hierro::ForwardPbrPlugin>(),
    "DefaultPlugins group expands ForwardPbrPlugin"
  );
  test::check(
    app.has_plugin<hierro::ClusteredLightPlugin>(),
    "DefaultPlugins group expands ClusteredLightPlugin"
  );
  test::check(
    app.has_plugin<hierro::TransparentPbrPlugin>(),
    "DefaultPlugins group expands TransparentPbrPlugin"
  );
  test::check(
    app.has_plugin<hierro::Effects3dPlugin>(),
    "DefaultPlugins group expands Effects3dPlugin"
  );
  test::check(
    app.has_plugin<hierro::ShaderHotReloadPlugin>(),
    "DefaultPlugins group expands ShaderHotReloadPlugin"
  );
  test::check(app.has_plugin<hierro::SkyboxPlugin>(), "DefaultPlugins group expands SkyboxPlugin");
  test::check(
    app.has_plugin<hierro::PostProcessPlugin>(),
    "DefaultPlugins group expands PostProcessPlugin"
  );
  test::check(
    app.has_plugin<hierro::SsrPlugin>() && app.has_plugin<hierro::SsgiPlugin>(),
    "DefaultPlugins registers screen-space effects for camera-component opt-in"
  );
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(
    render != nullptr && render->get_renderer().is_headless(),
    "headless DefaultPlugins installs a headless renderer"
  );

  hierro::App rt_fallback_app;
  DefaultPluginsOptions rt_fallback_config;
  rt_fallback_config.windowed = false;
  rt_fallback_config.render = hierro::RenderConfig { 16, 16 };
  rt_fallback_config.renderer = hierro::MainRendererMode::Deferred;
  rt_fallback_config.rt_fallback = true;
  HIERRO_ASSIGN_OR_RETURN(
    auto rt_builder,
    hierro::test_support::build_default_plugins(rt_fallback_config)
  );
  rt_fallback_app.add_plugins(std::move(rt_builder));
  HIERRO_RETURN_IF_ERROR(rt_fallback_app.finish());
  test::check(
    rt_fallback_app.has_plugin<hierro::RayTracingScenePlugin>()
      && rt_fallback_app.has_plugin<hierro::SsrRtFallbackPlugin>()
      && rt_fallback_app.has_plugin<hierro::SsgiRtFallbackPlugin>(),
    "DefaultPlugins registers RT fallback plugins and the ray-tracing scene"
  );

  hierro::App disabled_app;
  DefaultPluginsOptions disabled_config;
  disabled_config.windowed = false;
  disabled_config.render = hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm };
  disabled_config.enable_shader_hot_reload = false;
  HIERRO_ASSIGN_OR_RETURN(
    auto disabled_builder,
    hierro::test_support::build_default_plugins(disabled_config)
  );
  disabled_app.add_plugins(std::move(disabled_builder));
  HIERRO_RETURN_IF_ERROR(disabled_app.finish());
  test::check(
    !disabled_app.has_plugin<hierro::ShaderHotReloadPlugin>(),
    "DefaultPlugins honors top-level plugin disable switches"
  );

  hierro::App screen_app;
  DefaultPluginsOptions screen_config;
  screen_config.windowed = false;
  screen_config.render = hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm };
  screen_config.renderer = hierro::MainRendererMode::Deferred;
  HIERRO_ASSIGN_OR_RETURN(auto screen_builder, hierro::test_support::build_default_plugins(screen_config));
  screen_app.add_plugins(std::move(screen_builder));
  HIERRO_RETURN_IF_ERROR(screen_app.finish());
  test::check(
    screen_app.has_plugin<hierro::HiZPlugin>() && screen_app.has_plugin<hierro::SsrPlugin>()
      && screen_app.has_plugin<hierro::SsgiPlugin>(),
    "DefaultPlugins registers HiZ/SSR/SSGI with deferred rendering and post-processing"
  );

  hierro::App hiz_app;
  DefaultPluginsOptions hiz_config;
  hiz_config.windowed = false;
  hiz_config.render = hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm };
  hiz_config.renderer = hierro::MainRendererMode::Deferred;
  hiz_config.occlusion_mode = hierro::OcclusionCullingMode::HiZ;
  HIERRO_ASSIGN_OR_RETURN(auto hiz_builder, hierro::test_support::build_default_plugins(hiz_config));
  hiz_app.add_plugins(std::move(hiz_builder));
  HIERRO_RETURN_IF_ERROR(hiz_app.finish());
  test::check(
    hiz_app.has_plugin<hierro::HiZPlugin>() && hiz_app.has_plugin<hierro::HiZCullingPlugin>()
      && !hiz_app.has_plugin<hierro::OcclusionCullingPlugin>(),
    "DefaultPlugins selects HiZ culling when requested"
  );
  test::check(
    hiz_app.world().resource<hierro::OcclusionCullingInfo>().two_phase_hiz,
    "HiZ mode publishes the two-phase occlusion marker"
  );

  hierro::App msaa_app;
  DefaultPluginsOptions msaa_config;
  msaa_config.windowed = false;
  msaa_config.render = hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm };
  msaa_config.msaa = hierro::SampleCount::e4;
  HIERRO_ASSIGN_OR_RETURN(auto msaa_builder, hierro::test_support::build_default_plugins(msaa_config));
  msaa_app.add_plugins(std::move(msaa_builder));
  HIERRO_RETURN_IF_ERROR(msaa_app.finish());
  test::check(
    !msaa_app.has_plugin<hierro::SsrPlugin>() && !msaa_app.has_plugin<hierro::SsgiPlugin>(),
    "DefaultPlugins disables SSR/SSGI with MSAA"
  );
  return hierro::Ok();
}

hierro::Status run_shadow_texel_snapping() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  hierro::World scene;
  const auto camera = create_entity(scene, "camera");
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 3.f, 0.f };
  scene.registry().emplace<hierro::Camera>(camera);
  const auto light = create_entity(scene, "light");
  hierro::DirectionalLight directional;
  directional.direction = { -0.4f, -1.f, -0.2f };
  directional.shadow_max_distance = 6.f;
  scene.registry().emplace<hierro::DirectionalLight>(light, directional);

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), renderer->resources(), 1.f));
  const auto& first_camera = scene.registry().ctx().get<hierro::FrameCamera>();
  const auto& frame_lights = scene.registry().ctx().get<hierro::FrameLights>();
  const hierro::CascadedShadowSettings settings;
  const std::array<float, 4> resolutions { 2048.f, 2048.f, 2048.f, 2048.f };
  const auto first =
    hierro::compute_shadow_cascades(first_camera, frame_lights, settings, resolutions);
  scene.registry().get<hierro::Transform>(camera).position.x += 0.0001f;
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), renderer->resources(), 1.f));
  const auto& second_camera = scene.registry().ctx().get<hierro::FrameCamera>();
  const auto second = hierro::compute_shadow_cascades(
    second_camera,
    scene.registry().ctx().get<hierro::FrameLights>(),
    settings,
    resolutions
  );
  test::check(
    matrix_near(first.view_proj[0], second.view_proj[0]),
    "sub-texel camera motion leaves the shadow light matrix snapped"
  );
  return hierro::Ok();
}

hierro::Status run_scene_render_plugin_topology() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  // Deliberately register the render stack in reverse dependency order.
  app.add_plugin<hierro::PostProcessPlugin>();
  app.add_plugin<hierro::SkyboxPlugin>();
  app.add_plugin<hierro::ForwardPbrPlugin>();
  app.add_plugin<hierro::CascadedShadowPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(app.has_plugin<hierro::CascadedShadowPlugin>(), "cascaded shadow plugin is built");
  test::check(app.has_plugin<hierro::ForwardPbrPlugin>(), "forward plugin is built");
  test::check(app.has_plugin<hierro::SkyboxPlugin>(), "skybox plugin is built");
  test::check(app.has_plugin<hierro::PostProcessPlugin>(), "post process plugin is built");
  return hierro::Ok();
}

hierro::Status run_post_process_hdr() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("post-process test requires RenderPlugin");
    }
    auto& graph = render->graph();
    (void)graph.add_color_target(hierro::Format::eR16G16B16A16F);
    (void)graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = hierro::ImageId { 1 };
  forward.hdr_target = false;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  hierro::PostProcessConfig post;
  post.output_target = hierro::ImageId { 2 };
  post.enable_bloom = true;
  app.add_plugin<hierro::PostProcessPlugin>(post);
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    auto view = world.registry().view<hierro::Camera>();
    if (!view.empty()) {
      world.registry().emplace_or_replace<hierro::PostProcess>(
        *view.begin(),
        hierro::PostProcess {
          .exposure = 1.f,
          .radial_blur_strength = 0.75f,
          .vignette_strength = 0.6f,
          .vignette_softness = 0.3f,
          .vignette_color = { 0.2f, 0.f, 0.f },
        }
      );
    }
  });
  HIERRO_RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "post-process test has RenderDevice");
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(hierro::ImageId { 2 }));
  test::check(readback.width == W && readback.height == H, "post-process output extent");
  bool non_black = false;
  for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
    if (readback.pixels[i] != 0 || readback.pixels[i + 1] != 0 || readback.pixels[i + 2] != 0) {
      non_black = true;
      break;
    }
  }
  test::check(non_black, "post-process HDR output is not black");
  auto camera_view = app.world().registry().view<hierro::Camera>();
  if (!camera_view.empty()) {
    app.world().registry().get<hierro::PostProcess>(*camera_view.begin()).enabled = false;
    HIERRO_RETURN_IF_ERROR(app.update());
    HIERRO_ASSIGN_OR_RETURN(auto without_post, render->get_renderer().readback_image(hierro::ImageId { 2 }));
    test::check(
      without_post.pixels != readback.pixels,
      "PostProcess camera component directly changes tonemap output"
    );
  }
  return hierro::Ok();
}

hierro::Status run_invalid_default_plugins_modes() {
  DefaultPluginsOptions deferred_msaa;
  deferred_msaa.renderer = hierro::MainRendererMode::Deferred;
  deferred_msaa.msaa = hierro::SampleCount::e4;
  auto deferred = hierro::test_support::build_default_plugins(deferred_msaa);
  test::check(
    !deferred && deferred.error().code == hierro::Code::InvalidArgument,
    "deferred renderer rejects MSAA"
  );

  return hierro::Ok();
}

hierro::Status run_deferred_taa_topology() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::PostProcessPlugin>();
  app.add_plugin<hierro::TaaPlugin>();
  app.add_plugin<hierro::SkyboxPlugin>();
  app.add_plugin<hierro::DeferredPbrPlugin>();
  app.add_plugin<hierro::CascadedShadowPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    app.has_plugin<hierro::CascadedShadowPlugin>(),
    "deferred cascaded shadow plugin is built"
  );
  test::check(app.has_plugin<hierro::DeferredPbrPlugin>(), "deferred plugin is built");
  test::check(app.has_plugin<hierro::TaaPlugin>(), "TAA plugin is built");
  test::check(app.has_plugin<hierro::PostProcessPlugin>(), "post process plugin is built");
  return hierro::Ok();
}

hierro::Status run_taa_jitter() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  app.add_plugin<hierro::TaaPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }),
      hierro::Camera {},
      hierro::TemporalAntiAliasing {}
    );
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.update());

  const auto& first_camera = app.world().resource<hierro::FrameCamera>();
  const auto& first_temporal = app.world().resource<hierro::FrameTemporalCamera>();
  const glm::vec2 first_jitter = first_temporal.jitter_ndc;
  const glm::mat4 first_view_proj = first_camera.view_proj_unjittered;
  test::check(glm::length(first_jitter) > 0.f, "TAA jitter is non-zero");
  test::check(
    !matrix_near(first_camera.proj, first_camera.proj_unjittered),
    "TAA jitter modifies only the jittered projection"
  );

  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& second_temporal = app.world().resource<hierro::FrameTemporalCamera>();
  test::check(first_jitter != second_temporal.jitter_ndc, "TAA jitter changes between frames");
  test::check(
    matrix_near(first_view_proj, second_temporal.prev_view_proj_unjittered),
    "TAA retains the previous unjittered matrix"
  );

  const glm::vec2 disabled_jitter = second_temporal.jitter_ndc;
  auto camera_view = app.world().registry().view<hierro::Camera>();
  app.world().registry().get<hierro::TemporalAntiAliasing>(*camera_view.begin()).enabled = false;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    second_temporal.jitter_ndc == disabled_jitter && !second_temporal.history_valid,
    "disabled TAA skips jitter and invalidates history"
  );
  return hierro::Ok();
}

hierro::Status run_main_renderer_conflict() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::ForwardPbrPlugin>();
  app.add_plugin<hierro::DeferredPbrPlugin>();
  auto status = app.finish();
  test::check(
    !status && status.error().code == hierro::Code::InvalidArgument
      && status.error().message == "a main renderer plugin is already registered",
    "forward and deferred main renderers are mutually exclusive"
  );
  return hierro::Ok();
}

hierro::Status run_deferred_pbr() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("deferred test requires RenderPlugin");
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
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "deferred test has RenderDevice");
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(hierro::ImageId { 1 }));
  bool non_black = false;
  for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
    if (readback.pixels[i] != 0 || readback.pixels[i + 1] != 0 || readback.pixels[i + 2] != 0) {
      non_black = true;
      break;
    }
  }
  test::check(non_black, "deferred PBR renders a non-black image");
  return hierro::Ok();
}

hierro::Status run_cascaded_shadow_splits() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  hierro::World scene;
  const auto camera = create_entity(scene, "camera");
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 3.f, 5.f };
  scene.registry().emplace<hierro::Camera>(camera);
  const auto light = create_entity(scene, "light");
  hierro::DirectionalLight directional;
  directional.direction = { -0.4f, -1.f, -0.2f };
  directional.shadow_max_distance = 20.f;
  scene.registry().emplace<hierro::DirectionalLight>(light, directional);
  hierro::CascadedShadowSettings settings;
  settings.cascade_count = 4;
  settings.max_distance = 20.f;
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), renderer->resources(), 1.f));
  const std::array<float, 4> resolutions { 2048.f, 2048.f, 2048.f, 2048.f };
  const auto data = hierro::compute_shadow_cascades(
    scene.registry().ctx().get<hierro::FrameCamera>(),
    scene.registry().ctx().get<hierro::FrameLights>(),
    settings,
    resolutions
  );
  test::check(data.count == 4, "cascaded shadows expose four layers");
  bool increasing = true;
  for (uint32_t i = 1; i < data.count; ++i) {
    increasing = increasing && data.split_depths[i] > data.split_depths[i - 1];
  }
  test::check(increasing, "cascade split depths increase monotonically");
  return hierro::Ok();
}

struct FrustumSceneState {
  entt::entity front = entt::null;
};

hierro::Status run_shadow_resolution_split() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  hierro::World scene;
  const auto camera = create_entity(scene, "camera");
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 3.f, 5.f };
  scene.registry().emplace<hierro::Camera>(camera);
  const auto light = create_entity(scene, "light");
  hierro::DirectionalLight directional;
  directional.direction = { -0.4f, -1.f, -0.2f };
  directional.shadow_max_distance = 20.f;
  scene.registry().emplace<hierro::DirectionalLight>(light, directional);
  hierro::CascadedShadowSettings settings;
  settings.cascade_count = 4;
  settings.max_distance = 20.f;
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), renderer->resources(), 1.f));
  const auto& frame_camera = scene.registry().ctx().get<hierro::FrameCamera>();
  const auto& frame_lights = scene.registry().ctx().get<hierro::FrameLights>();
  const std::array<float, 4> full { 2048.f, 2048.f, 2048.f, 2048.f };
  const std::array<float, 4> varied { 2048.f, 1024.f, 1024.f, 1024.f };
  const auto baseline = hierro::compute_shadow_cascades(frame_camera, frame_lights, settings, full);
  const auto downscaled =
    hierro::compute_shadow_cascades(frame_camera, frame_lights, settings, varied);
  bool texel_ratio = downscaled.count == 4;
  for (uint32_t i = 0; i < downscaled.count; ++i) {
    const float expected = baseline.world_texel[i] * (full[i] / varied[i]);
    texel_ratio = texel_ratio && std::abs(downscaled.world_texel[i] - expected) < 1e-4f;
  }
  test::check(texel_ratio, "per-cascade shadow resolutions scale world texels");

  const auto first = downscaled.view_proj[1];
  scene.registry().get<hierro::Transform>(camera).position.x += 0.0001f;
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), renderer->resources(), 1.f));
  const auto second = hierro::compute_shadow_cascades(
    scene.registry().ctx().get<hierro::FrameCamera>(),
    scene.registry().ctx().get<hierro::FrameLights>(),
    settings,
    varied
  );
  test::check(
    matrix_near(first, second.view_proj[1]),
    "per-cascade texel snapping survives sub-texel camera motion"
  );
  return hierro::Ok();
}

hierro::Status run_plugin_integration() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_system(hierro::Stage::Startup, setup_plugin_scene);
  HIERRO_RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "RenderPlugin installs RenderDevice");
  const auto& state = app.world().resource<IntegrationState>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(state.color));
  const auto pixel = [&readback](uint32_t x, uint32_t y, uint32_t channel) {
    return readback.pixels[(size_t(y) * readback.width + x) * 4 + channel];
  };
  const bool left_red = pixel(18, 32, 0) > 200 && pixel(18, 32, 1) < 50;
  const bool right_green = pixel(46, 32, 1) > 200 && pixel(46, 32, 0) < 50;
  test::check(left_red, "plugin scene extracts and renders the left draw");
  test::check(right_green, "plugin scene extracts and renders the right draw");
  return hierro::Ok();
}

hierro::Status run_screen_space_topology() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::HiZPlugin>();
  app.add_plugin<hierro::SsrPlugin>();
  app.add_plugin<hierro::SsgiPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(app.has_plugin<hierro::HiZPlugin>(), "HiZ topology builds");
  test::check(app.has_plugin<hierro::SsrPlugin>(), "SSR topology builds");
  test::check(app.has_plugin<hierro::SsgiPlugin>(), "SSGI topology builds");
  return hierro::Ok();
}

hierro::Status run_screen_space_headless(bool ssr, bool ssgi) {
  constexpr uint32_t W = 32, H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("screen-space test requires RenderPlugin");
    }
    const auto target = render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    render->graph().export_image(target);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig deferred;
  deferred.target = hierro::ImageId { 1 };
  deferred.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
  app.add_plugin<hierro::HiZPlugin>();
  if (ssr) {
    app.add_plugin<hierro::SsrPlugin>();
  }
  if (ssgi) {
    app.add_plugin<hierro::SsgiPlugin>();
  }
  hierro::PostProcessConfig post;
  post.output_target = hierro::ImageId { 1 };
  post.enable_bloom = false;
  app.add_plugin<hierro::PostProcessPlugin>(post);
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  for (uint32_t frame = 0; frame < 3; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  test::check(
    app.has_plugin<hierro::SsrPlugin>() == ssr && app.has_plugin<hierro::SsgiPlugin>() == ssgi,
    ssr ? "SSR-only pipeline contains no SSGI plugin" : "SSGI-only pipeline contains no SSR plugin"
  );
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("screen-space test lost RenderDevice");
  }
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(hierro::ImageId { 1 }));
  int total = 0;
  for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
    total += readback.pixels[i] + readback.pixels[i + 1] + readback.pixels[i + 2];
  }
  test::check(
    total > 0,
    ssr ? "SSR-only pipeline renders a non-black image"
        : "SSGI-only pipeline renders a non-black image"
  );
  return hierro::Ok();
}

hierro::Status run_clustered_light_empty_fast_path() {
  constexpr uint32_t W = 16, H = 16;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::ClusteredLightPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera {}
    );
    return hierro::Ok();
  });

  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    !app.world().resource<hierro::FrameClusteredLights>().valid
      && app.world().resource<hierro::FrameClusteredLights>().light_count == 0,
    "clustered culling stays empty when no local lights exist"
  );

  const auto light = app.world().spawn(
    hierro::Transform { .position = { 0.f, 1.f, 0.f } },
    hierro::PointLight { .intensity = 2.f, .range = 8.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& clustered = app.world().resource<hierro::FrameClusteredLights>();
  test::check(
    clustered.valid && clustered.light_count == 1 && clustered.lights_buffer != 0,
    "adding a local light re-enables clustered culling on that frame"
  );

  app.world().despawn(light);
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    !app.world().resource<hierro::FrameClusteredLights>().valid
      && app.world().resource<hierro::FrameClusteredLights>().light_count == 0,
    "removing the final local light disables clustered culling again"
  );
  return hierro::Ok();
}

hierro::Status run_clustered_transparent_topology() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 16, 16 });
  // Deliberately reverse the lighting/transparent/post stack.
  app.add_plugin<hierro::PostProcessPlugin>();
  app.add_plugin<hierro::TaaPlugin>();
  app.add_plugin<hierro::TransparentPbrPlugin>();
  app.add_plugin<hierro::SsgiPlugin>();
  app.add_plugin<hierro::SsrPlugin>();
  app.add_plugin<hierro::SkyboxPlugin>();
  app.add_plugin<hierro::DeferredPbrPlugin>();
  app.add_plugin<hierro::ClusteredLightPlugin>();
  app.add_plugin<hierro::CascadedShadowPlugin>();
  app.add_plugin<hierro::HiZPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(app.has_plugin<hierro::ClusteredLightPlugin>(), "clustered light topology builds");
  test::check(app.has_plugin<hierro::TransparentPbrPlugin>(), "transparent PBR topology builds");
  test::check(app.has_plugin<hierro::DeferredPbrPlugin>(), "deferred topology builds");
  test::check(app.has_plugin<hierro::TaaPlugin>(), "TAA topology builds after transparency");
  test::check(app.has_plugin<hierro::PostProcessPlugin>(), "post-process topology builds");
  return hierro::Ok();
}

hierro::Status run_rt_fallback_combinations() {
  for (const bool ssr : { true, false }) {
    for (const bool ssgi : { true, false }) {
      if (!ssr && !ssgi) {
        continue;
      }
      constexpr uint32_t W = 32, H = 32;
      hierro::App app;
      app.add_plugin<hierro::TimePlugin>(0.016f);
      app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
      app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
        auto* render = world.try_resource<hierro::RenderDevice>();
        if (!render) {
          return hierro::FailedPrecondition("RT fallback test requires RenderPlugin");
        }
        (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
        return hierro::Ok();
      });
      app.add_plugin<hierro::ScenePlugin>();
      app.add_plugin<hierro::TransformPlugin>();
      app.add_plugin<hierro::RayTracingScenePlugin>();
      if (ssr) {
        app.add_plugin<hierro::HiZPlugin>();
        app.add_plugin<hierro::SsrPlugin>();
      }
      if (ssgi) {
        if (!ssr) {
          app.add_plugin<hierro::HiZPlugin>();
        }
        app.add_plugin<hierro::SsgiPlugin>();
      }
      if (ssr) {
        app.add_plugin<hierro::SsrRtFallbackPlugin>();
      }
      if (ssgi) {
        app.add_plugin<hierro::SsgiRtFallbackPlugin>();
      }
      hierro::DeferredPbrConfig deferred;
      deferred.target = hierro::ImageId { 1 };
      deferred.hdr_target = false;
      app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
      hierro::PostProcessConfig post;
          post.output_target = hierro::ImageId { 1 };
      post.enable_bloom = false;
      app.add_plugin<hierro::PostProcessPlugin>(post);
      app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
      for (uint32_t frame = 0; frame < 3; ++frame) {
        HIERRO_RETURN_IF_ERROR(app.update());
      }
      const auto& data = app.world().resource<hierro::SceneRayTracingData>();
      test::check(
        app.world().has_resource<hierro::SceneRayTracingData>(),
        "RT fallback combination has scene ray-tracing data"
      );
      if (ssr) {
        const auto& settings = app.world().resource<hierro::SsrRtFallbackSettings>();
        test::check(
          settings.trace_shadows == (data.active_backend == hierro::RayTraceBackend::Hardware),
          "SSR RT shadows default to hardware-only"
        );
      }
      if (ssgi) {
        const auto& settings = app.world().resource<hierro::SsgiRtFallbackSettings>();
        test::check(
          settings.trace_shadows == (data.active_backend == hierro::RayTraceBackend::Hardware),
          "SSGI RT shadows default to hardware-only"
        );
      }
    }
  }
  return hierro::Ok();
}

hierro::Status run_screen_space_without_hiz_contract() {
  for (const bool ssgi : { false, true }) {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::TransformPlugin>();
    app.add_plugin<hierro::DeferredPbrPlugin>();
    if (ssgi) {
      app.add_plugin<hierro::SsgiPlugin>();
    } else {
      app.add_plugin<hierro::SsrPlugin>();
    }
    HIERRO_RETURN_IF_ERROR(app.finish());
    HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
    auto* render = app.world().try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("missing Hi-Z contract test requires RenderDevice");
    }
    const std::string expected =
      std::string(ssgi ? "ssgi" : "ssr") + " skipped: missing scene Hi-Z target";
    bool diagnosed = false;
    for (const auto& message : render->graph().diagnostics()) {
      diagnosed = diagnosed || message == expected;
    }
    test::check(
      diagnosed,
      ssgi ? "SSGI without HiZPlugin skips gracefully with a missing Hi-Z diagnostic"
           : "SSR without HiZPlugin skips gracefully with a missing Hi-Z diagnostic"
    );
  }
  return hierro::Ok();
}

hierro::Status run_hiz_culling_without_hiz_contract() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::DeferredPbrPlugin>();
  app.add_plugin<hierro::HiZCullingPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("missing Hi-Z culling contract test requires RenderDevice");
  }
  bool diagnosed = false;
  for (const auto& message : render->graph().diagnostics()) {
    diagnosed = diagnosed || message.starts_with("hiz_culling skipped:");
  }
  test::check(
    diagnosed,
    "HiZCullingPlugin without HiZPlugin skips gracefully with a diagnostic"
  );
  return hierro::Ok();
}

hierro::Status run_missing_rt_fallback_data_contract() {
  for (const bool ssr : { true, false }) {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::RayTracingScenePlugin>();
    if (ssr) {
      app.add_plugin<hierro::SsrRtFallbackPlugin>();
    } else {
      app.add_plugin<hierro::SsgiRtFallbackPlugin>();
    }
    HIERRO_RETURN_IF_ERROR(app.finish());
    test::check(
      ssr ? app.has_plugin<hierro::SsrRtFallbackPlugin>()
          : app.has_plugin<hierro::SsgiRtFallbackPlugin>(),
      ssr ? "SsrRtFallbackPlugin builds without SsrPlugin"
          : "SsgiRtFallbackPlugin builds without SsgiPlugin"
    );
    HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
    auto* render = app.world().try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("RT fallback contract test requires RenderDevice");
    }
    const std::string expected =
      std::string(ssr ? "ssr_rt_fallback" : "ssgi_rt_fallback")
      + " skipped: missing ";
    bool diagnosed = false;
    for (const auto& message : render->graph().diagnostics()) {
      diagnosed = diagnosed || message.starts_with(expected);
    }
    test::check(
      diagnosed,
      ssr ? "SSR RT fallback without SsrPlugin records a diagnostic and skips"
          : "SSGI RT fallback without SsgiPlugin records a diagnostic and skips"
    );
  }
  return hierro::Ok();
}

hierro::Status run_pbr_fluent_composition() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  hierro::PbrConfig config;
  config.shadows = false;
  auto builder = hierro::PbrPlugin(config)
                   .disable<hierro::TaaPlugin>()
                   .add<FluentPbrMarkerPlugin>();
  test::check(
    builder.contains<hierro::TaaPlugin>() && !builder.is_enabled<hierro::TaaPlugin>()
      && builder.contains<FluentPbrMarkerPlugin>(),
    "PbrPlugin fluent disable/add updates the plugin group builder"
  );
  auto replaced = hierro::PbrPlugin(config)
                    .replace<hierro::SkyboxPlugin, FluentPbrMarkerPlugin>();
  test::check(
    replaced.contains<FluentPbrMarkerPlugin>()
      && !replaced.contains<hierro::SkyboxPlugin>(),
    "PbrPlugin fluent replace swaps a group entry"
  );
  auto configured = hierro::PbrPlugin(config).set<hierro::PostProcessPlugin>(
    hierro::PostProcessConfig { .enable_bloom = false }
  );
  test::check(
    configured.contains<hierro::PostProcessPlugin>(),
    "PbrPlugin fluent set configures a group entry"
  );
  auto reenabled = hierro::PbrPlugin(config)
                     .disable<hierro::TaaPlugin>()
                     .enable<hierro::TaaPlugin>();
  test::check(
    reenabled.is_enabled<hierro::TaaPlugin>(),
    "PbrPlugin fluent enable re-enables a group entry"
  );
  app.add_plugins(std::move(builder));
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    !app.has_plugin<hierro::TaaPlugin>() && app.has_plugin<FluentPbrMarkerPlugin>(),
    "PbrPlugin fluent composition expands into the finished app"
  );
  return hierro::Ok();
}

hierro::Status run_shader_hot_reload() {
  constexpr uint32_t W = 8, H = 8;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("shader reload test requires RenderPlugin");
  }
  auto& renderer = render->get_renderer();

  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("hierro_shader_reload_" + std::to_string(unique));
  std::error_code fs_error;
  if (!std::filesystem::create_directories(directory, fs_error) || fs_error) {
    return hierro::IoError("failed to create shader reload test directory");
  }
  const auto source_dir = std::filesystem::current_path() / "shaders";
  const auto source_heap = source_dir / "scene_mesh.spv";
  const auto test_heap = directory / "scene_mesh.spv";
  const auto copy = [](const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code error;
    std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, error);
    return !error;
  };
  if (!copy(source_heap, test_heap)) {
    std::filesystem::remove_all(directory, fs_error);
    return hierro::IoError("failed to copy shader files for reload test");
  }
  const auto read_bytes = [](const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::vector<uint8_t>(
      std::istreambuf_iterator<char>(file),
      std::istreambuf_iterator<char>()
    );
  };
  const auto original_heap = read_bytes(test_heap);
  const auto original_time = std::filesystem::last_write_time(test_heap, fs_error);
  test::check(!original_heap.empty() && !fs_error, "hot reload starts with a valid SPIR-V shader");

  hierro::PipelineDesc desc;
  desc.shader = test_heap;
  desc.color_formats = { hierro::Format::eR8G8B8A8Unorm };
  desc.graphics.fragment_entry = "fragMain";
  auto pipeline = renderer.create_pipeline(desc);
  test::check(static_cast<bool>(pipeline), "hot reload test creates a cached pipeline");
  if (!pipeline) {
    std::filesystem::remove_all(directory, fs_error);
    return hierro::Ok();
  }
  hierro::Pipeline* const pipeline_address = *pipeline;

  std::filesystem::last_write_time(test_heap, original_time + std::chrono::seconds(5), fs_error);
  auto reloaded = renderer.reload_modified_pipelines(false);
  test::check(
    static_cast<bool>(reloaded) && reloaded->reloaded_pipelines >= 1,
    "hot reload rebuilds a modified SPIR-V pipeline"
  );
  test::check(
    renderer.create_pipeline(desc) == pipeline_address,
    "hot reload keeps the original Pipeline* address"
  );

  {
    std::ofstream corrupt(test_heap, std::ios::binary | std::ios::trunc);
    const uint32_t invalid = 0xdeadbeefu;
    corrupt.write(reinterpret_cast<const char*>(&invalid), sizeof(invalid));
  }
  auto failed = renderer.reload_modified_pipelines(true);
  test::check(
    static_cast<bool>(failed) && failed->failed_pipelines >= 1,
    "invalid shader reload fails without destroying the old pipeline"
  );
  test::check(
    renderer.create_pipeline(desc) == pipeline_address,
    "failed hot reload preserves the original Pipeline* address"
  );

  {
    std::ofstream restore(test_heap, std::ios::binary | std::ios::trunc);
    restore.write(
      reinterpret_cast<const char*>(original_heap.data()),
      static_cast<std::streamsize>(original_heap.size())
    );
  }
  std::filesystem::last_write_time(test_heap, original_time, fs_error);
  std::filesystem::remove_all(directory, fs_error);
  return hierro::Ok();
}

hierro::Status run_transparent_forward_msaa() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::ClusteredLightPlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  forward.hdr_target = false;
  forward.samples = hierro::SampleCount::e4;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  app.add_plugin<hierro::TransparentPbrPlugin>();
  app.add_system(hierro::Stage::Startup, setup_transparent_scene);
  for (uint32_t frame = 0; frame < 2; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  const size_t center = (size_t(H / 2) * W + W / 2) * 4;
  test::check(
    readback.pixels[center] > 10 && readback.pixels[center + 2] > 10,
    "transparent glass blends on the Forward MSAA path"
  );
  return hierro::Ok();
}

hierro::Status run_transparent_headless() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("transparent test requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    const auto final_target = render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    render->graph().export_image(final_target);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::ClusteredLightPlugin>();
  hierro::DeferredPbrConfig deferred;
  deferred.target = hierro::ImageId { 1 };
  deferred.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
  app.add_plugin<hierro::TransparentPbrPlugin>();
  hierro::PostProcessConfig post;
  post.output_target = hierro::ImageId { 2 };
  post.enable_bloom = false;
  app.add_plugin<hierro::PostProcessPlugin>(post);
  app.add_system(hierro::Stage::Startup, setup_transparent_scene);

  for (uint32_t frame = 0; frame < 3; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  test::check(
    app.world().has_resource<hierro::FrameClusteredLights>(),
    "clustered light data is published"
  );
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(hierro::ImageId { 2 }));
  const size_t center = (size_t(H / 2) * W + W / 2) * 4;
  const auto red = readback.pixels[center + 0];
  const auto blue = readback.pixels[center + 2];
  test::check(
    red > 10 && blue > 10,
    "transparent glass blends with the opaque background instead of replacing it"
  );
  return hierro::Ok();
}

hierro::Status run_resource_ref_counts() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 16, 16 }));
  auto& resources = renderer->resources();
  const auto initial = resources.stats();

  HIERRO_ASSIGN_OR_RETURN(auto mesh, resources.add_mesh("ref_mesh", hierro::MeshData::cube()));
  test::check(
    resources.stats().meshes == initial.meshes + 1,
    "ResourceManager stats count live meshes"
  );
  resources.retain(mesh);
  resources.retain(mesh);
  test::check(resources.ref_count(mesh) == 2, "mesh retain increments its reference count");
  resources.release(mesh);
  test::check(
    resources.get(mesh) != nullptr && resources.ref_count(mesh) == 1,
    "the first mesh release keeps the resource alive"
  );
  resources.release(mesh);
  test::check(
    resources.get(mesh) == nullptr && resources.ref_count(mesh) == 0
      && resources.stats().meshes == initial.meshes,
    "the final mesh release destroys the resource"
  );

  HIERRO_ASSIGN_OR_RETURN(auto manual, resources.add_mesh("manual_mesh", hierro::MeshData::cube()));
  test::check(resources.ref_count(manual) == 0, "manual mesh resources start unreferenced");
  resources.release(manual);
  test::check(
    resources.get(manual) != nullptr,
    "release does not destroy a manual ref-count 0 mesh"
  );
  HIERRO_RETURN_IF_ERROR(resources.destroy(manual));
  test::check(resources.stats().meshes == initial.meshes, "manual mesh destroy preserves stats");

  constexpr std::array<uint8_t, 4> pixel { 255, 255, 255, 255 };
  HIERRO_ASSIGN_OR_RETURN(
    auto texture,
    hierro::Texture::create(*renderer, { 1, 1, hierro::Format::eR8G8B8A8Unorm, pixel.data() })
  );
  HIERRO_ASSIGN_OR_RETURN(auto texture_handle, resources.add_texture("ref_texture", std::move(texture)));
  resources.retain(texture_handle);
  resources.release(texture_handle);
  test::check(
    resources.get(texture_handle) == nullptr && resources.ref_count(texture_handle) == 0,
    "texture retain/release follows the same lifecycle"
  );

  hierro::BufferDesc buffer_desc;
  buffer_desc.size = 16;
  buffer_desc.usage = hierro::BufferUsage::eStorage;
  HIERRO_ASSIGN_OR_RETURN(auto buffer, resources.create_buffer("ref_buffer", buffer_desc));
  resources.retain(buffer);
  resources.retain(buffer);
  resources.release(buffer);
  test::check(
    resources.get(buffer) != nullptr && resources.ref_count(buffer) == 1,
    "buffer retain/release keeps the first reference alive"
  );
  resources.release(buffer);
  test::check(
    resources.get(buffer) == nullptr && resources.ref_count(buffer) == 0,
    "the final buffer release destroys the resource"
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto explicit_mesh,
    resources.add_mesh("explicit_mesh", hierro::MeshData::cube())
  );
  resources.retain(explicit_mesh);
  HIERRO_RETURN_IF_ERROR(resources.destroy(explicit_mesh));
  test::check(
    resources.ref_count(explicit_mesh) == 0,
    "explicit destroy clears a tracked reference count"
  );
  for (uint32_t frame = 0; frame < 2; ++frame) {
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  }
  return hierro::Ok();
}

hierro::Status run_mesh_asset_lifecycle() {
  hierro::App app;
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 16, 16 });
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto& world = app.world();
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("mesh asset test requires RenderDevice");
  }
  const auto data = hierro::MeshData::cube();
  HIERRO_ASSIGN_OR_RETURN(auto asset, hierro::add_mesh(world, data, "asset_mesh"));
  test::check(asset.valid(), "add_mesh creates a Handle<MeshAsset>");
  auto* assets = world.try_resource<hierro::Assets<hierro::MeshAsset>>();
  const auto* mesh_asset = assets ? assets->get(asset) : nullptr;
  test::check(
    mesh_asset != nullptr && mesh_asset->vertex_count == data.vertices.size()
      && mesh_asset->index_count == data.indices.size(),
    "MeshAsset records mesh counts"
  );
  const auto mesh = hierro::resolve_mesh_handle(world, asset);
  test::check(
    mesh.valid() && render->resources().get(mesh) != nullptr
      && render->resources().ref_count(mesh) == 1,
    "MeshAsset retains its GPU mesh exactly once"
  );
  test::check(
    hierro::register_mesh_asset(world, mesh) == asset && render->resources().ref_count(mesh) == 1,
    "register_mesh_asset deduplicates an existing MeshHandle"
  );
  HIERRO_RETURN_IF_ERROR(hierro::remove_mesh_asset(world, asset));
  test::check(
    hierro::resolve_mesh_handle(world, asset).valid() == false
      && render->resources().get(mesh) == nullptr,
    "removing a MeshAsset releases its retained mesh"
  );
  return hierro::Ok();
}

hierro::Status run_scene_resource_gc() {
  hierro::App app;
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 });
  app.add_plugin<hierro::ScenePlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto& world = app.world();
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("scene GC test requires RenderDevice");
  }
  auto& resources = render->resources();
  const auto initial = resources.stats();

  constexpr std::array<uint8_t, 4> pixel { 255, 255, 255, 255 };
  HIERRO_ASSIGN_OR_RETURN(
    auto texture_asset,
    hierro::add_texture(
      world,
      hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, pixel.data() }
    )
  );
  const auto texture_handle = hierro::resolve_texture_handle(world, texture_asset);
  HIERRO_ASSIGN_OR_RETURN(auto mesh_asset, hierro::add_mesh(world, hierro::MeshData::cube(), "gc_mesh"));
  const auto mesh = hierro::resolve_mesh_handle(world, mesh_asset);
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial material;
  material.albedo_texture = texture_asset;
  const auto material_handle = materials.add(material);
  const auto setup_stats = resources.stats();

  const auto parent =
    world.spawn(hierro::Transform {}, hierro::MeshRenderer { mesh_asset, material_handle, true });
  const auto child =
    world.spawn(hierro::Transform {}, hierro::MeshRenderer { mesh_asset, material_handle, true });
  world.set_parent(child, parent);
  test::check(
    resources.ref_count(mesh) == 1 && resources.ref_count(texture_handle) == 1,
    "MeshAsset owns the shared mesh while TextureAsset owns its texture"
  );
  test::check(
    resources.stats().meshes == setup_stats.meshes
      && resources.stats().textures == setup_stats.textures,
    "shared scene resources do not change live resource counts"
  );

  world.despawn(child);
  test::check(
    resources.ref_count(mesh) == 1 && resources.get(mesh) != nullptr
      && resources.ref_count(texture_handle) == 1,
    "destroying one shared mesh renderer keeps the MeshAsset alive"
  );

  HIERRO_ASSIGN_OR_RETURN(
    auto mesh_b_asset,
    hierro::add_mesh(world, hierro::MeshData::sphere(), "gc_mesh_b")
  );
  const auto mesh_b = hierro::resolve_mesh_handle(world, mesh_b_asset);
  const auto material_b = materials.add(material);
  world.registry().patch<hierro::MeshRenderer>(parent, [&](hierro::MeshRenderer& renderer) {
    renderer.mesh = mesh_b_asset;
    renderer.material = material_b;
  });
  HIERRO_RETURN_IF_ERROR(hierro::remove_mesh_asset(world, mesh_asset));
  test::check(
    resources.get(mesh) == nullptr && resources.ref_count(mesh_b) == 1
      && resources.ref_count(texture_handle) == 1,
    "removing the old MeshAsset releases its retained mesh"
  );
  test::check(
    !materials.contains(material_handle) && materials.contains(material_b),
    "replacing the last material user removes the old material asset"
  );

  world.despawn_recursive(parent);
  test::check(
    resources.get(mesh_b) != nullptr && resources.ref_count(mesh_b) == 1,
    "recursive scene despawn does not release the MeshAsset-owned mesh"
  );
  HIERRO_RETURN_IF_ERROR(hierro::remove_mesh_asset(world, mesh_b_asset));
  test::check(
    resources.get(mesh_b) == nullptr && resources.ref_count(mesh_b) == 0
      && resources.get(texture_handle) != nullptr && resources.ref_count(texture_handle) == 1,
    "removing the final MeshAsset releases the mesh while the TextureAsset stays alive"
  );
  test::check(
    resources.stats().meshes == initial.meshes
      && resources.stats().textures == setup_stats.textures,
    "asset removal returns mesh resources and keeps the registered texture asset"
  );
  test::check(
    !materials.contains(material_handle) && !materials.contains(material_b),
    "the last material reference removes the material asset"
  );
  auto& texture_assets = world.resource<hierro::Assets<hierro::TextureAsset>>();
  test::check(texture_assets.remove(texture_asset), "TextureAsset removal unregisters the asset");
  resources.release(texture_handle);
  test::check(
    resources.get(texture_handle) == nullptr && resources.ref_count(texture_handle) == 0,
    "releasing the final TextureAsset reference destroys the GPU texture"
  );
  for (uint32_t frame = 0; frame < 2; ++frame) {
    HIERRO_RETURN_IF_ERROR(render->renderer->render_frame());
  }
  return hierro::Ok();
}

std::vector<float> make_split_hdr(uint32_t width, uint32_t height) {
  std::vector<float> pixels(size_t(width) * height * 4u);
  for (uint32_t y = 0; y < height; ++y) {
    const bool upper = y < height / 2;
    const glm::vec3 color = upper ? glm::vec3(1.8f, 0.9f, 0.15f) : glm::vec3(0.02f, 0.15f, 0.8f);
    for (uint32_t x = 0; x < width; ++x) {
      const size_t index = (size_t(y) * width + x) * 4u;
      pixels[index + 0] = color.x;
      pixels[index + 1] = color.y;
      pixels[index + 2] = color.z;
      pixels[index + 3] = 1.f;
    }
  }
  return pixels;
}

hierro::Status setup_environment_scene(hierro::World& world, bool metal) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("environment IBL test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto sphere,
    hierro::add_mesh(world, hierro::MeshData::sphere(), "environment_sphere")
  );
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial material;
  material.base_color = { 1.f, 1.f, 1.f, 1.f };
  material.metallic = metal ? 1.f : 0.f;
  material.roughness = metal ? 0.05f : 0.5f;
  world.spawn(
    hierro::Transform { .scale = { 0.9f, 0.9f, 0.9f } },
    hierro::MeshRenderer { sphere, materials.add(material), true }
  );
  const auto camera = world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  auto& environment = world.resource<hierro::Environment>();
  environment.ambient_intensity = 0.f;
  environment.background_color = { 0.f, 0.f, 0.f };
  hierro::DirectionalLight directional;
  directional.intensity = 0.f;
  directional.cast_shadows = false;
  world.spawn(directional);

  constexpr uint32_t HDRI_W = 16;
  constexpr uint32_t HDRI_H = 8;
  const auto pixels = make_split_hdr(HDRI_W, HDRI_H);
  HIERRO_ASSIGN_OR_RETURN(
    auto environment_asset,
    hierro::add_environment_map_from_equirectangular(world, HDRI_W, HDRI_H, pixels, 16)
  );
  world.registry().emplace<hierro::EnvironmentMap>(
    camera,
    hierro::EnvironmentMap { environment_asset, 1.f, 0.f }
  );
  return hierro::Ok();
}

hierro::Status run_environment_sh9() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    constexpr uint32_t W = 8;
    constexpr uint32_t H = 4;
    std::vector<float> pixels(size_t(W) * H * 4u, 1.f);
    HIERRO_ASSIGN_OR_RETURN(
      auto handle,
      hierro::add_environment_map_from_equirectangular(world, W, H, pixels, 8)
    );
    auto* assets = world.try_resource<hierro::Assets<hierro::EnvironmentMapAsset>>();
    const auto* asset = assets ? assets->get(handle) : nullptr;
    test::check(asset != nullptr, "programmatic environment map is registered");
    if (!asset) {
      return hierro::Internal("environment map asset is missing");
    }
    test::check(
      std::abs(asset->sh_irradiance[0].x - 1.f) < 0.02f
        && std::abs(asset->sh_irradiance[0].y - 1.f) < 0.02f
        && std::abs(asset->sh_irradiance[0].z - 1.f) < 0.02f,
      "uniform white HDRI projects to unit L2 SH irradiance"
    );
    bool higher_bands_zero = true;
    for (size_t band = 1; band < asset->sh_irradiance.size(); ++band) {
      higher_bands_zero = higher_bands_zero && std::abs(asset->sh_irradiance[band].x) < 0.02f
        && std::abs(asset->sh_irradiance[band].y) < 0.02f
        && std::abs(asset->sh_irradiance[band].z) < 0.02f;
    }
    test::check(higher_bands_zero, "uniform HDRI has zero L2 SH higher bands");
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  return hierro::Ok();
}

hierro::Status run_environment_specular(bool deferred) {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  if (deferred) {
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::TransformPlugin>();
    hierro::DeferredPbrConfig config;
    config.target = color;
    config.hdr_target = false;
    app.add_plugin<hierro::DeferredPbrPlugin>(config);
  } else {
    add_scene_render_plugins(app, color);
  }
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    return setup_environment_scene(world, true);
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  const size_t center = (size_t(32) * readback.width + 32) * 4;
  const int luma = int(readback.pixels[center]) + int(readback.pixels[center + 1])
    + int(readback.pixels[center + 2]);
  test::check(
    luma > 20,
    deferred ? "deferred metallic sphere samples prefiltered HDRI"
             : "forward metallic sphere samples prefiltered HDRI"
  );
  return hierro::Ok();
}

hierro::Status run_environment_diffuse(bool deferred) {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  if (deferred) {
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::TransformPlugin>();
    hierro::DeferredPbrConfig config;
    config.target = color;
    config.hdr_target = false;
    app.add_plugin<hierro::DeferredPbrPlugin>(config);
  } else {
    add_scene_render_plugins(app, color);
  }
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    return setup_environment_scene(world, false);
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  const auto sample = [&readback](uint32_t x, uint32_t y) {
    const size_t index = (size_t(y) * readback.width + x) * 4;
    return std::array<int, 3> {
      int(readback.pixels[index]),
      int(readback.pixels[index + 1]),
      int(readback.pixels[index + 2]),
    };
  };
  const auto top = sample(32, 24);
  const auto bottom = sample(32, 40);
  test::check(
    top[0] > top[2] + 5 && bottom[2] > bottom[0] + 5,
    deferred ? "deferred dielectric receives warm-top/cool-bottom SH irradiance"
             : "forward dielectric receives warm-top/cool-bottom SH irradiance"
  );
  return hierro::Ok();
}

hierro::Status run_environment_skybox() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color, false, true);
  entt::entity camera_entity = entt::null;
  app.add_system(hierro::Stage::Startup, [&camera_entity](hierro::World& world) -> hierro::Status {
    camera_entity = world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera {},
      hierro::Skybox {}
    );
    auto& environment = world.resource<hierro::Environment>();
    environment.background_color = { 0.8f, 0.02f, 0.02f };
    environment.ambient_intensity = 0.f;
    hierro::DirectionalLight directional;
    directional.intensity = 0.f;
    directional.cast_shadows = false;
    world.spawn(directional);

    constexpr uint32_t HDRI_W = 8;
    constexpr uint32_t HDRI_H = 4;
    std::vector<float> pixels(size_t(HDRI_W) * HDRI_H * 4u);
    for (size_t texel = 0; texel < pixels.size(); texel += 4) {
      pixels[texel + 0] = 0.05f;
      pixels[texel + 1] = 0.2f;
      pixels[texel + 2] = 0.9f;
      pixels[texel + 3] = 1.f;
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto handle,
      hierro::add_environment_map_from_equirectangular(world, HDRI_W, HDRI_H, pixels, 8)
    );
    world.registry().emplace<hierro::EnvironmentMap>(
      camera_entity,
      hierro::EnvironmentMap { handle, 1.f, 0.f }
    );
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto with_hdri, render->get_renderer().readback_image(color));
  const size_t center = (size_t(32) * with_hdri.width + 32) * 4;
  test::check(
    with_hdri.pixels[center + 2] > with_hdri.pixels[center] + 20,
    "skybox samples the EnvironmentMap HDRI"
  );

  app.world().registry().remove<hierro::EnvironmentMap>(camera_entity);
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto fallback, render->get_renderer().readback_image(color));
  test::check(
    fallback.pixels[center] > fallback.pixels[center + 2] + 20,
    "skybox falls back to background_color when EnvironmentMap is removed"
  );
  return hierro::Ok();
}

struct CubemapSeamPush {
  uint32_t cube_tex = UINT32_MAX;
  uint32_t cube_samp = UINT32_MAX;
  uint32_t output_image = UINT32_MAX;
  uint32_t pad0 = 0;
};

static_assert(sizeof(CubemapSeamPush) == 16);

std::vector<float> make_smooth_hdr(uint32_t width, uint32_t height) {
  std::vector<float> pixels(size_t(width) * height * 4u);
  for (uint32_t y = 0; y < height; ++y) {
    const float theta = (float(y) + 0.5f) / float(height) * glm::pi<float>();
    const float sin_theta = std::sin(theta);
    const float cos_theta = std::cos(theta);
    for (uint32_t x = 0; x < width; ++x) {
      const float phi = (float(x) + 0.5f) / float(width) * glm::two_pi<float>();
      const glm::vec3 direction(sin_theta * std::cos(phi), cos_theta, sin_theta * std::sin(phi));
      const size_t index = (size_t(y) * width + x) * 4u;
      pixels[index + 0] = 0.5f + 0.25f * direction.x;
      pixels[index + 1] = 0.5f + 0.25f * direction.y;
      pixels[index + 2] = 0.5f + 0.25f * direction.z;
      pixels[index + 3] = 1.f;
    }
  }
  return pixels;
}

hierro::Status run_environment_cubemap_seams() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 16, 16 });
  hierro::Handle<hierro::EnvironmentMapAsset> environment;
  app.add_system(hierro::Stage::Startup, [&environment](hierro::World& world) -> hierro::Status {
    constexpr uint32_t W = 64;
    constexpr uint32_t H = 32;
    const auto pixels = make_smooth_hdr(W, H);
    HIERRO_ASSIGN_OR_RETURN(
      environment,
      hierro::add_environment_map_from_equirectangular(world, W, H, pixels, 64)
    );
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("cubemap seam test requires RenderDevice");
  }
  auto* assets = app.world().try_resource<hierro::Assets<hierro::EnvironmentMapAsset>>();
  const auto* asset = assets ? assets->get(environment) : nullptr;
  if (!asset) {
    return hierro::Internal("cubemap seam test environment asset is missing");
  }
  auto* texture = render->resources().get(asset->cubemap);
  if (!texture) {
    return hierro::Internal("cubemap seam test environment texture is missing");
  }
  HIERRO_ASSIGN_OR_RETURN(auto handles, texture->handles());

  const auto output = render->graph().add_storage_target(hierro::Format::eR32G32B32A32F, { 2, 4 });
  auto& pass = render->graph().add_pass("cubemap_seam_test");
  pass.write(output);
  HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/cubemap_seam_test.spv"));
  pass.on_execute([handles, output](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto output_image, ctx.storage(output));
    ctx.push_data(CubemapSeamPush { handles.texture, handles.sampler, output_image, 0 });
    return ctx.dispatch_2d(2, 4, 1, 1);
  });
  HIERRO_RETURN_IF_ERROR(render->get_renderer().render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto pixels, render->get_renderer().readback<float>(output));
  if (pixels.size() != 2 * 4 * 4) {
    return hierro::Internal("cubemap seam test readback size mismatch");
  }

  for (uint32_t row = 0; row < 4; ++row) {
    const size_t a = (size_t(row) * 2u) * 4u;
    const size_t b = (size_t(row) * 2u + 1u) * 4u;
    const float difference = std::max(
      {
        std::abs(pixels[a + 0] - pixels[b + 0]),
        std::abs(pixels[a + 1] - pixels[b + 1]),
        std::abs(pixels[a + 2] - pixels[b + 2]),
      }
    );
    const std::string label = "cubemap seam pair " + std::to_string(row) + " is continuous";
    test::check(difference < 0.03f, label.c_str());
  }
  return hierro::Ok();
}

hierro::Status run_default_plugins_builder_headless() {
  hierro::App app;
  app.add_plugins(hierro::DefaultPlugins {}.headless({ 128, 128 }));
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::from_xyz(0.f, 0.f, 3.f),
      hierro::Camera::perspective(60.f, 0.1f, 100.f),
      hierro::DirectionalLight {}
    );
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    !app.has_plugin<hierro::WindowPlugin>() && !app.world().has_resource<hierro::Window>(),
    "DefaultPlugins::headless omits WindowPlugin"
  );
#if HIERRO_ENABLE_DEBUG_TOOLS
  test::check(
    !app.has_plugin<hierro::DebugOverlayPlugin>(),
    "DefaultPlugins::headless omits DebugOverlayPlugin"
  );
#endif
#if defined(HIERRO_HAS_IPC)
  auto* headless_remote = app.world().try_resource<hierro::RemoteServer>();
  test::check(
    app.has_plugin<hierro::RemotePlugin>() && headless_remote != nullptr
      && !headless_remote->ipc().path().empty(),
    "DefaultPlugins::headless auto-registers and listens on RemotePlugin"
  );
#endif
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(
    render != nullptr && render->get_renderer().is_headless()
      && render->get_renderer().get_extent().width == 128
      && render->get_renderer().get_extent().height == 128,
    "DefaultPlugins::headless configures the headless render extent"
  );
  auto* provider_resource =
    app.world().try_resource<std::shared_ptr<hierro::SurfaceProvider>>();
  test::check(
    provider_resource && *provider_resource && (*provider_resource)->is_headless()
      && (*provider_resource)->extent().width == 128
      && (*provider_resource)->extent().height == 128,
    "headless RenderPlugin registers a HeadlessSurfaceProvider automatically"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    render != nullptr && render->get_renderer().get_extent().width == 128,
    "DefaultPlugins::headless renders without opening a window"
  );
#if defined(HIERRO_HAS_IPC)
  if (auto* resize_remote = app.world().try_resource<hierro::RemoteServer>();
      resize_remote && render && provider_resource && *provider_resource) {
    const auto resized = resize_remote->call(
      "render/resize",
      hierro::IpcJson { { "width", 64 }, { "height", 48 } }
    );
    auto* headless_provider =
      dynamic_cast<hierro::HeadlessSurfaceProvider*>(provider_resource->get());
    const auto* resize_events = app.world().try_resource<hierro::Events<hierro::SurfaceResized>>();
    test::check(
      resized && (*resized)["ok"].get<bool>() && render->get_renderer().get_extent().width == 64
        && render->get_renderer().get_extent().height == 48 && headless_provider != nullptr
        && headless_provider->extent().width == 64 && headless_provider->extent().height == 48
        && headless_provider->consume_resized() && resize_events
        && resize_events->current().size() == 1
        && resize_events->current().front().width == 64
        && resize_events->current().front().height == 48,
      "render/resize updates the renderer and surface provider and emits SurfaceResized"
    );
    const auto bad_resize = resize_remote->call(
      "render/resize",
      hierro::IpcJson { { "width", 0 }, { "height", 48 } }
    );
    test::check(
      !bad_resize && bad_resize.error().code == hierro::Code::InvalidArgument,
      "render/resize rejects zero extents"
    );
  }
#endif
#if defined(HIERRO_HAS_IPC)
  {
    hierro::App windowless_app;
    windowless_app.add_plugins(
      hierro::DefaultPlugins {}
        .disable<hierro::WindowPlugin>()
        .set<hierro::RenderPlugin>(
          hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm }
        )
    );
    HIERRO_RETURN_IF_ERROR(windowless_app.finish());
    auto* remote = windowless_app.world().try_resource<hierro::RemoteServer>();
    test::check(
      windowless_app.has_plugin<hierro::RemotePlugin>() && remote != nullptr
        && remote->ipc().path().empty(),
      "DefaultPlugins registers RemotePlugin without listening by default"
    );
  }
  {
    const auto path =
      "/tmp/hierro-default-remote-" + std::to_string(::getpid()) + ".sock";
    std::error_code error;
    std::filesystem::remove(path, error);
    hierro::App remote_app;
    remote_app.add_plugins(
      hierro::DefaultPlugins {}
        .remote(hierro::RemoteConfig { .socket_path = path })
        .disable<hierro::WindowPlugin>()
        .set<hierro::RenderPlugin>(
          hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm }
        )
    );
    HIERRO_RETURN_IF_ERROR(remote_app.finish());
    auto* remote = remote_app.world().try_resource<hierro::RemoteServer>();
    test::check(
      remote != nullptr && remote->ipc().path() == path && std::filesystem::exists(path),
      "DefaultPlugins::remote explicitly enables socket listening"
    );
    HIERRO_RETURN_IF_ERROR(remote_app.shutdown());
    test::check(
      !std::filesystem::exists(path),
      "explicit DefaultPlugins remote socket is cleaned up on shutdown"
    );
    std::filesystem::remove(path, error);
  }
#endif
  return hierro::Ok();
}

} // namespace

int suite_render_plugins() {
  HIERRO_EXIT_IF_ERROR(run_debug_registration_and_presets());
  HIERRO_EXIT_IF_ERROR(run_configured_plugins());
  HIERRO_EXIT_IF_ERROR(run_pbr_materials());
  HIERRO_EXIT_IF_ERROR(run_custom_material());
  HIERRO_EXIT_IF_ERROR(run_shadow_map());
  HIERRO_EXIT_IF_ERROR(run_forward_pbr_plugin());
  HIERRO_EXIT_IF_ERROR(run_runtime_toggles());
  HIERRO_EXIT_IF_ERROR(run_flat_ambient());
  HIERRO_EXIT_IF_ERROR(run_environment_sh9());
  HIERRO_EXIT_IF_ERROR(run_environment_specular(false));
  HIERRO_EXIT_IF_ERROR(run_environment_specular(true));
  HIERRO_EXIT_IF_ERROR(run_environment_diffuse(false));
  HIERRO_EXIT_IF_ERROR(run_environment_diffuse(true));
  HIERRO_EXIT_IF_ERROR(run_environment_skybox());
  HIERRO_EXIT_IF_ERROR(run_environment_cubemap_seams());
  HIERRO_EXIT_IF_ERROR(run_point_light());
  HIERRO_EXIT_IF_ERROR(run_skybox());
  HIERRO_EXIT_IF_ERROR(run_default_plugins_headless());
  HIERRO_EXIT_IF_ERROR(run_secondary_camera_and_graph_ui());
  HIERRO_EXIT_IF_ERROR(run_shader_hot_reload());
  HIERRO_EXIT_IF_ERROR(run_rt_fallback_combinations());
  HIERRO_EXIT_IF_ERROR(run_missing_rt_fallback_data_contract());
  HIERRO_EXIT_IF_ERROR(run_screen_space_without_hiz_contract());
  HIERRO_EXIT_IF_ERROR(run_hiz_culling_without_hiz_contract());
  HIERRO_EXIT_IF_ERROR(run_clustered_light_empty_fast_path());
  HIERRO_EXIT_IF_ERROR(run_clustered_transparent_topology());
  HIERRO_EXIT_IF_ERROR(run_transparent_forward_msaa());
  HIERRO_EXIT_IF_ERROR(run_transparent_headless());
  HIERRO_EXIT_IF_ERROR(run_screen_space_topology());
  HIERRO_EXIT_IF_ERROR(run_screen_space_headless(true, false));
  HIERRO_EXIT_IF_ERROR(run_screen_space_headless(false, true));
  HIERRO_EXIT_IF_ERROR(run_shadow_texel_snapping());
  HIERRO_EXIT_IF_ERROR(run_scene_render_plugin_topology());
  HIERRO_EXIT_IF_ERROR(run_post_process_hdr());
  HIERRO_EXIT_IF_ERROR(run_invalid_default_plugins_modes());
  HIERRO_EXIT_IF_ERROR(run_deferred_taa_topology());
  HIERRO_EXIT_IF_ERROR(run_taa_jitter());
  HIERRO_EXIT_IF_ERROR(run_pbr_fluent_composition());
  HIERRO_EXIT_IF_ERROR(run_main_renderer_conflict());
  HIERRO_EXIT_IF_ERROR(run_deferred_pbr());
  HIERRO_EXIT_IF_ERROR(run_cascaded_shadow_splits());
  HIERRO_EXIT_IF_ERROR(run_shadow_resolution_split());
  HIERRO_EXIT_IF_ERROR(run_plugin_integration());
  HIERRO_EXIT_IF_ERROR(run_resource_ref_counts());
  HIERRO_EXIT_IF_ERROR(run_mesh_asset_lifecycle());
  HIERRO_EXIT_IF_ERROR(run_scene_resource_gc());
  HIERRO_EXIT_IF_ERROR(run_default_plugins_builder_headless());
  return 0;
}
