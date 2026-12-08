#include "scene_test_support.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/sss_plugin.hpp"

namespace {

constexpr uint32_t kW = 64;
constexpr uint32_t kH = 64;
constexpr float kNearPlane = 0.1f;
constexpr float kFarPlane = 20.f;
constexpr float kNearDepth = 3.8f;
constexpr float kFarDepth = 4.f;

struct ExternalGBufferSetup final: hierro::Plugin {
  std::string_view name() const override {
    return "external_gbuffer_test_setup";
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return { hierro::plugin_id<hierro::RenderPlugin>() };
  }

  hierro::Status build(hierro::App& app) override {
    auto* render = app.world().try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("external G-Buffer setup requires RenderPlugin");
    }

    std::vector<uint8_t> albedo(kW * kH * 4);
    std::vector<uint8_t> normal(kW * kH * 4);
    std::vector<float> depth(kW * kH);
    for (uint32_t y = 0; y < kH; ++y) {
      for (uint32_t x = 0; x < kW; ++x) {
        const size_t pixel = size_t(y) * kW + x;
        const bool near_half = x < kW / 2;
        const uint8_t height = near_half ? 230 : 150;
        albedo[pixel * 4 + 0] = height;
        albedo[pixel * 4 + 1] = near_half ? 170 : 130;
        albedo[pixel * 4 + 2] = 90;
        albedo[pixel * 4 + 3] = 0; // metallic
        normal[pixel * 4 + 0] = 128; // world +Z packed
        normal[pixel * 4 + 1] = 128;
        normal[pixel * 4 + 2] = 255;
        normal[pixel * 4 + 3] = 205; // roughness ~= 0.8
        depth[pixel] = near_half ? kNearDepth : kFarDepth;
      }
    }

    hierro::TextureDesc albedo_desc;
    albedo_desc.width = kW;
    albedo_desc.height = kH;
    albedo_desc.format = hierro::Format::eR8G8B8A8Unorm;
    albedo_desc.data = albedo.data();
    albedo_desc.filter = hierro::TextureFilter::eNearest;
    ASSIGN_OR_RETURN(
      auto albedo_handle,
      render->resources().create_texture("test.external.albedo", albedo_desc)
    );

    hierro::TextureDesc normal_desc = albedo_desc;
    normal_desc.data = normal.data();
    ASSIGN_OR_RETURN(
      auto normal_handle,
      render->resources().create_texture("test.external.normal", normal_desc)
    );

    hierro::TextureDesc depth_desc;
    depth_desc.width = kW;
    depth_desc.height = kH;
    depth_desc.format = hierro::Format::eR32Sfloat;
    depth_desc.data = depth.data();
    depth_desc.filter = hierro::TextureFilter::eNearest;
    ASSIGN_OR_RETURN(
      auto depth_handle,
      render->resources().create_texture("test.external.depth", depth_desc)
    );

    hierro::ExternalGBufferInput input;
    input.enabled = true;
    input.replace_scene_geometry = true;
    input.albedo_metallic = albedo_handle;
    input.normal_roughness = normal_handle;
    input.depth = depth_handle;
    input.normal_space = hierro::ExternalNormalSpace::World;
    input.normal_packed_01 = true;
    input.depth_mode = hierro::ExternalDepthMode::LinearView;
    input.depth_near = kNearPlane;
    input.depth_far = kFarPlane;
    input.default_metallic = 0.f;
    input.default_roughness = 0.8f;
    app.insert_resource<hierro::ExternalGBufferInput>(input);
    return hierro::Ok();
  }
};

hierro::Status setup_external_scene(hierro::World& world) {
  const auto camera = world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 0.f }, { 0.f, 0.f, -1.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera::perspective(50.f, kNearPlane, kFarPlane),
    hierro::AmbientOcclusion {},
    hierro::ScreenSpaceShadows { .max_distance = 8.f, .max_steps = 64, .thickness = 1.f }
  );
  (void)camera;
  hierro::DirectionalLight light;
  light.direction = glm::normalize(glm::vec3(0.95f, 0.f, -0.312f));
  light.color = { 1.f, 0.92f, 0.82f };
  light.intensity = 3.f;
  light.cast_shadows = false;
  world.spawn(light);
  auto& environment = world.resource<hierro::Environment>();
  environment.ibl_intensity = 0.8f;
  environment.draw_skybox = false;
  environment.diffuse_model = hierro::DiffuseModel::Eon;
  return hierro::Ok();
}

uint64_t luma_sum(const hierro::Snapshot& snapshot) {
  uint64_t sum = 0;
  for (size_t i = 0; i + 2 < snapshot.pixels.size(); i += 4) {
    sum += snapshot.pixels[i] + snapshot.pixels[i + 1] + snapshot.pixels[i + 2];
  }
  return sum;
}

size_t changed_pixels(const hierro::Snapshot& a, const hierro::Snapshot& b, int threshold = 2) {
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
  hierro::ExternalGBufferInput defaults;
  test::check(
    !defaults.enabled && defaults.replace_scene_geometry
      && defaults.normal_space == hierro::ExternalNormalSpace::World
      && defaults.depth_mode == hierro::ExternalDepthMode::Ndc01 && defaults.depth_near == 0.1f
      && defaults.depth_far == 100.f,
    "ExternalGBufferInput defaults are stable"
  );
  hierro::AmbientOcclusion ao_defaults;
  test::check(
    ao_defaults.enabled && ao_defaults.radius == 0.65f && ao_defaults.slice_count == 3
      && ao_defaults.steps_per_slice == 4 && ao_defaults.multi_bounce,
    "AmbientOcclusion defaults match the GTAO contract"
  );
  hierro::ScreenSpaceShadows shadow_defaults;
  test::check(
    shadow_defaults.enabled && shadow_defaults.max_distance == 4.f
      && shadow_defaults.max_steps == 32 && shadow_defaults.thickness == 0.15f,
    "ScreenSpaceShadows defaults match the SSS contract"
  );
  hierro::Environment environment;
  test::check(
    environment.diffuse_model == hierro::DiffuseModel::Eon,
    "Environment defaults to the Eon diffuse model"
  );

  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { kW, kH });
  const auto color = add_test_color_target(app);
  app.add_plugin<ExternalGBufferSetup>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig deferred;
  deferred.target = color;
  deferred.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
  app.add_plugin<hierro::GtaoPlugin>();
  app.add_plugin<hierro::ScreenSpaceShadowsPlugin>();
  app.add_system(hierro::Stage::Startup, setup_external_scene);
  RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("external G-Buffer test requires RenderDevice");
  }
  auto& graph = render->graph();
  test::check(
    graph.find_image(hierro::graph_slots::kGBufferMaterial).has_value()
      && graph.find_image(hierro::graph_slots::kAoRaw).has_value()
      && graph.find_image(hierro::graph_slots::kAoFiltered).has_value()
      && graph.find_image(hierro::graph_slots::kScreenSpaceShadow).has_value(),
    "deferred graph binds external G-Buffer injection, AO and screen-space shadow slots"
  );
  test::check(
    graph.find_pass("external_gbuffer_inject") != nullptr && graph.find_pass("gtao") != nullptr
      && graph.find_pass("gtao_blur") != nullptr
      && graph.find_pass("screen_space_shadows") != nullptr,
    "deferred effects register their render passes"
  );
  if (auto* gbuffer = graph.find_pass("deferred_gbuffer"); gbuffer) {
    test::check(!gbuffer->enabled(), "external G-Buffer replacement skips scene geometry");
  }

  ASSIGN_OR_RETURN(auto both, render->get_renderer().snapshot(color));
  test::check(luma_sum(both) > 0, "external 2.5D G-Buffer produces a non-black frame");

  auto& camera_component = app.world().registry().get<hierro::AmbientOcclusion>(
    *app.world().registry().view<hierro::AmbientOcclusion>().begin()
  );
  auto& shadow_component = app.world().registry().get<hierro::ScreenSpaceShadows>(
    *app.world().registry().view<hierro::ScreenSpaceShadows>().begin()
  );
  camera_component.enabled = false;
  shadow_component.enabled = false;
  RETURN_IF_ERROR(app.update());
  ASSIGN_OR_RETURN(auto plain, render->get_renderer().snapshot(color));
  test::check(luma_sum(plain) > 0, "external G-Buffer frame remains lit with effects disabled");

  camera_component.enabled = true;
  shadow_component.enabled = false;
  RETURN_IF_ERROR(app.update());
  ASSIGN_OR_RETURN(auto ao_only, render->get_renderer().snapshot(color));
  test::check(
    changed_pixels(plain, ao_only, 1) > 8,
    "GTAO modulates the external 2.5D G-Buffer lighting"
  );

  camera_component.enabled = false;
  shadow_component.enabled = true;
  RETURN_IF_ERROR(app.update());
  ASSIGN_OR_RETURN(auto shadow_only, render->get_renderer().snapshot(color));
  test::check(
    changed_pixels(plain, shadow_only, 1) > 8,
    "screen-space shadows modulate the external 2.5D G-Buffer lighting"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_external_gbuffer_effects());
  return test::report();
}
