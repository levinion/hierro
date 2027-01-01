#include "scene_test_support.hpp"
#include "hierro/scene/animation/animation_plugin.hpp"
#include "hierro/scene/asset/gltf_loader.hpp"
#include "hierro/scene/pbr/secondary_camera_plugin.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <string>

namespace {

struct SkinAsset {
  std::filesystem::path directory;
  std::filesystem::path gltf;
  std::filesystem::path bin;
};

void write_floats(std::vector<uint8_t>& bytes, size_t offset, std::initializer_list<float> values) {
  size_t index = 0;
  for (const float value : values) {
    std::memcpy(bytes.data() + offset + index * sizeof(float), &value, sizeof(float));
    ++index;
  }
}

void write_u16s(
  std::vector<uint8_t>& bytes,
  size_t offset,
  std::initializer_list<uint16_t> values
) {
  size_t index = 0;
  for (const uint16_t value : values) {
    std::memcpy(bytes.data() + offset + index * sizeof(uint16_t), &value, sizeof(uint16_t));
    ++index;
  }
}

void write_matrix(std::vector<uint8_t>& bytes, size_t offset, std::initializer_list<float> values) {
  write_floats(bytes, offset, values);
}

SkinAsset write_skin_asset() {
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  SkinAsset asset;
  asset.directory =
    std::filesystem::temp_directory_path() / ("hierro_skin_" + std::to_string(unique));
  std::filesystem::create_directories(asset.directory);
  asset.gltf = asset.directory / "skin.gltf";
  asset.bin = asset.directory / "skin.bin";

  std::vector<uint8_t> bytes(424, 0);
  // positions (4 x vec3)
  write_floats(bytes, 0, { 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f });
  // JOINTS_0 (4 x u16 vec4)
  write_u16s(bytes, 48, { 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0 });
  // WEIGHTS_0 (4 x vec4), two vertices blend both bones
  write_floats(
    bytes,
    80,
    { 1.f, 0.f, 0.f, 0.f, 0.5f, 0.5f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.5f, 0.5f, 0.f, 0.f }
  );
  // indices (6 x u16)
  write_u16s(bytes, 144, { 0, 1, 2, 1, 3, 2 });
  // inverse bind matrices (2 x mat4, column major)
  write_matrix(
    bytes,
    160,
    { 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f }
  );
  write_matrix(
    bytes,
    224,
    { 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, -1.f, 0.f, 0.f, 1.f }
  );
  // key times
  write_floats(bytes, 288, { 0.f, 1.f });
  // rotation keys (quaternion xyzw)
  write_floats(bytes, 296, { 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.7071068f, 0.7071068f });
  // translation keys facing +Y at the end (step interpolation)
  write_floats(bytes, 328, { 0.f, 0.f, 0.f, 0.f, 1.f, 0.f });
  // cubic scale keys: in-tangent, value, out-tangent for two keys
  write_floats(
    bytes,
    352,
    { 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 2.f, 2.f, 2.f, 1.f, 1.f, 1.f }
  );

  std::ofstream bin(asset.bin, std::ios::binary);
  bin.write(
    reinterpret_cast<const char*>(bytes.data()),
    static_cast<std::streamsize>(bytes.size())
  );
  bin.close();

  std::ofstream gltf(asset.gltf);
  gltf << R"JSON({
  "asset": { "version": "2.0", "generator": "hierro-test" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [
    { "name": "skinned_mesh", "mesh": 0, "skin": 0, "children": [ 1 ] },
    { "name": "bone0", "children": [ 2 ] },
    { "name": "bone1", "translation": [ 1.0, 0.0, 0.0 ] }
  ],
  "meshes": [ {
    "primitives": [ {
      "attributes": { "POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2 },
      "indices": 3,
      "material": 0
    } ]
  } ],
  "materials": [ {
    "pbrMetallicRoughness": {
      "baseColorFactor": [ 0.85, 0.25, 0.15, 1.0 ],
      "metallicFactor": 0.1,
      "roughnessFactor": 0.7
    }
  } ],
  "skins": [ { "joints": [ 1, 2 ], "inverseBindMatrices": 4 } ],
  "animations": [ {
    "name": "wave",
    "samplers": [
      { "input": 5, "output": 6, "interpolation": "LINEAR" },
      { "input": 5, "output": 7, "interpolation": "STEP" },
      { "input": 5, "output": 8, "interpolation": "CUBICSPLINE" }
    ],
    "channels": [
      { "sampler": 0, "target": { "node": 2, "path": "rotation" } },
      { "sampler": 1, "target": { "node": 1, "path": "translation" } },
      { "sampler": 2, "target": { "node": 2, "path": "scale" } }
    ]
  } ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3",
      "min": [ 0.0, 0.0, 0.0 ], "max": [ 1.0, 1.0, 0.0 ] },
    { "bufferView": 1, "componentType": 5123, "count": 4, "type": "VEC4" },
    { "bufferView": 2, "componentType": 5126, "count": 4, "type": "VEC4" },
    { "bufferView": 3, "componentType": 5123, "count": 6, "type": "SCALAR" },
    { "bufferView": 4, "componentType": 5126, "count": 2, "type": "MAT4" },
    { "bufferView": 5, "componentType": 5126, "count": 2, "type": "SCALAR" },
    { "bufferView": 6, "componentType": 5126, "count": 2, "type": "VEC4" },
    { "bufferView": 7, "componentType": 5126, "count": 2, "type": "VEC3" },
    { "bufferView": 8, "componentType": 5126, "count": 6, "type": "VEC3" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 48, "target": 34962 },
    { "buffer": 0, "byteOffset": 48, "byteLength": 32, "target": 34962 },
    { "buffer": 0, "byteOffset": 80, "byteLength": 64, "target": 34962 },
    { "buffer": 0, "byteOffset": 144, "byteLength": 12, "target": 34963 },
    { "buffer": 0, "byteOffset": 160, "byteLength": 128 },
    { "buffer": 0, "byteOffset": 288, "byteLength": 8 },
    { "buffer": 0, "byteOffset": 296, "byteLength": 32 },
    { "buffer": 0, "byteOffset": 328, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 352, "byteLength": 72 }
  ],
  "buffers": [ { "uri": "skin.bin", "byteLength": 424 } ]
})JSON";
  return asset;
}

hierro::Status run_parse() {
  const auto asset = write_skin_asset();
  HIERRO_ASSIGN_OR_RETURN(auto parsed, hierro::parse_gltf_cpu(asset.gltf));
  test::check(parsed.skins.size() == 1, "glTF parses a skin");
  test::check(
    parsed.skins.front().joints.size() == 2
      && parsed.skins.front().inverse_bind_matrices.size() == 2,
    "glTF parses joint nodes and inverse bind matrices"
  );
  test::check(
    parsed.nodes.size() == 3 && parsed.nodes[0].skin_index == 0,
    "glTF parses node skins"
  );
  test::check(parsed.meshes.size() == 1, "glTF parses the skinned mesh");
  const auto& skin_weights = parsed.meshes.front().data.skin_weights;
  test::check(skin_weights.size() == 4, "glTF imports one SkinVertex per vertex");
  test::check(
    std::abs(skin_weights[1].weights[0] + skin_weights[1].weights[1] - 1.f) < 0.0001f,
    "glTF skin weights are normalized"
  );
  test::check(
    skin_weights[1].joints[0] == 0 && skin_weights[1].joints[1] == 1,
    "glTF JOINTS_0 indices are preserved"
  );
  test::check(parsed.animations.size() == 1, "glTF parses an animation clip");
  const auto& animation = parsed.animations.front();
  test::check(
    animation.name == "wave" && animation.channels.size() == 3,
    "glTF parses all animation channels"
  );
  test::check(
    animation.channels[0].interpolation == hierro::AnimationInterpolation::Linear
      && animation.channels[1].interpolation == hierro::AnimationInterpolation::Step
      && animation.channels[2].interpolation == hierro::AnimationInterpolation::CubicSpline,
    "glTF preserves per-channel interpolation modes"
  );
  test::check(
    animation.channels[2].values.size() == 6,
    "glTF cubic spline channels use three values per key"
  );
  return hierro::Ok();
}

hierro::Status run_skin_lifecycle_and_crossfade() {
  const auto asset = write_skin_asset();
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.25f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::AnimationPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());

  HIERRO_ASSIGN_OR_RETURN(auto loaded, hierro::load_gltf(app.world(), asset.gltf, "animated"));
  app.world().spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "skinned scene has a render device");

  const auto loaded_mesh = hierro::resolve_mesh_handle(app.world(), loaded.meshes.front());
  HIERRO_ASSIGN_OR_RETURN(auto mesh_address, render->resources().mesh_address(loaded_mesh));
  test::check(mesh_address.skin_weights != 0, "skinned mesh uploads a skin-weight buffer");
  test::check(
    mesh_address.verts != 0 && mesh_address.indices != 0,
    "skinned mesh keeps static streams"
  );
  test::check(
    hierro::MeshData {}.skin_weights.empty(),
    "static MeshData does not allocate a skin-weight stream"
  );

  auto& registry = app.world().registry();
  const auto skinned_entities = registry.view<hierro::SkinnedMesh>();
  test::check(!skinned_entities.empty(), "glTF attaches SkinnedMesh to the skinned node");
  const auto skinned_entity = *skinned_entities.begin();
  auto& skinned = registry.get<hierro::SkinnedMesh>(skinned_entity);
  test::check(skinned.joints.size() == 2, "SkinnedMesh resolves both joint entities");

  const auto player_entities = registry.view<hierro::AnimationPlayer>();
  test::check(!player_entities.empty(), "glTF attaches AnimationPlayer to the loaded root");
  const auto player_entity = *player_entities.begin();
  auto& player = registry.get<hierro::AnimationPlayer>(player_entity);
  test::check(
    player.clips.size() == 1 && player.active_clip.valid(),
    "AnimationPlayer starts clip 0"
  );

  const auto bind_before = skinned.joint_matrices;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    skinned.joint_matrices.size() == 2 && skinned.joint_matrices != bind_before,
    "AnimationPlugin writes changing joint matrices"
  );
  const auto first_pose = skinned.joint_matrices;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(skinned.joint_matrices != first_pose, "joint matrices advance with playback time");
  test::check(player.time > 0.f, "AnimationPlayer advances time");
  const auto* linear_rotation = registry.try_get<hierro::Transform>(player.nodes[2]);
  const auto* cubic_scale = registry.try_get<hierro::Transform>(player.nodes[2]);
  const auto expected_rotation = glm::angleAxis(glm::radians(45.f), glm::vec3(0.f, 0.f, 1.f));
  test::check(
    linear_rotation
      && std::abs(
           std::abs(glm::dot(glm::normalize(linear_rotation->rotation), expected_rotation)) - 1.f
         )
        < 0.002f,
    "linear interpolation rotates halfway at the clip midpoint"
  );
  std::fprintf(
    stderr,
    "SCALE %f TIME %f\n",
    cubic_scale ? cubic_scale->scale.x : -1.f,
    player.time
  );
  test::check(
    cubic_scale && std::abs(cubic_scale->scale.x - 1.5f) < 0.001f,
    "cubic spline interpolation evaluates values and tangents at the midpoint"
  );

  const auto& draws = app.world().resource<hierro::FrameDraws>();
  bool extracted_joints = false;
  for (const auto& draw : draws.items) {
    extracted_joints = extracted_joints || draw.joint_matrices.size() == 2;
  }
  test::check(extracted_joints, "extract copies joint matrices into DrawItem");

  auto& clips = app.world().resource<hierro::Assets<hierro::AnimationClip>>();
  auto second = *clips.get(player.active_clip);
  second.name = "second_wave";
  const auto second_clip = clips.add(second);
  player.clips.push_back(second_clip);
  player.crossfade(second_clip, 0.5f);
  test::check(player.previous_clip.valid(), "crossfade keeps the previous clip for blending");
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(player.previous_clip.valid(), "crossfade remains active during its duration");
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(!player.previous_clip.valid(), "crossfade clears after its duration");

  player.time = 0.75f;
  player.looping = false;
  player.playing = true;
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto* step_bone = registry.try_get<hierro::Transform>(player.nodes[1]);
  test::check(
    step_bone && std::abs(step_bone->position.y - 1.f) < 0.001f,
    "step interpolation clamps to the final key"
  );
  const auto* final_scale_bone = registry.try_get<hierro::Transform>(player.nodes[2]);
  test::check(
    final_scale_bone && std::abs(final_scale_bone->scale.x - 2.f) < 0.001f,
    "cubic spline sampling returns the final value rather than its out-tangent"
  );

  const auto skinned_mesh = hierro::resolve_mesh_handle(app.world(), loaded.meshes.front());
  const auto meshes_before = render->resources().stats();
  app.world().despawn_recursive(loaded.root);
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    render->resources().stats().meshes == meshes_before.meshes
      && render->resources().get(skinned_mesh) != nullptr,
    "MeshAsset keeps the skinned mesh alive after despawn_recursive"
  );
  HIERRO_RETURN_IF_ERROR(hierro::remove_mesh_asset(app.world(), loaded.meshes.front()));
  test::check(
    render->resources().get(skinned_mesh) == nullptr,
    "removing a MeshAsset releases skinned mesh GPU resources"
  );
  test::check(registry.valid(player_entity) == false, "despawn_recursive releases the animator");
  return hierro::Ok();
}

hierro::Status run_headless_skinning(bool deferred) {
  const auto asset = write_skin_asset();
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.25f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::AnimationPlugin>();
  hierro::CascadedShadowConfig shadows;
  shadows.resolution = 512;
  shadows.cascade_count = 1;
  app.add_plugin<hierro::CascadedShadowPlugin>(shadows);
  if (deferred) {
    hierro::DeferredPbrConfig config;
    config.target = color;
    config.hdr_target = false;
    app.add_plugin<hierro::DeferredPbrPlugin>(config);
  } else {
    hierro::ForwardPbrConfig config;
    config.target = color;
    config.hdr_target = false;
    app.add_plugin<hierro::ForwardPbrPlugin>(config);
  }
  app.add_system(hierro::Stage::Startup, [asset](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera {}
    );
    hierro::DirectionalLight light;
    light.direction = { -0.3f, -1.f, -0.2f };
    light.intensity = 3.f;
    world.spawn(light);
    world.spawn(hierro::Transform {}, hierro::SceneRoot { asset.gltf, true });

    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("skinning render test requires RenderPlugin");
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto static_mesh,
      hierro::add_mesh(world, hierro::MeshData::quad(), "static_quad")
    );
    auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
    hierro::StandardMaterial material;
    material.base_color = { 0.2f, 0.4f, 0.9f, 1.f };
    world.spawn(
      hierro::Transform { .position = { 0.f, -1.f, -1.5f }, .scale = { 2.f, 2.f, 1.f } },
      hierro::MeshRenderer { static_mesh, materials.add(material), true }
    );
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  // The first two frames cover SceneRoot loading, skinning, CSM and extraction.
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  bool non_black = false;
  for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
    if (readback.pixels[i] != 0 || readback.pixels[i + 1] != 0 || readback.pixels[i + 2] != 0) {
      non_black = true;
      break;
    }
  }
  test::check(non_black, "headless renderer draws a skinned glTF scene");

  auto& player = app.world().registry().get<hierro::AnimationPlayer>(
    *app.world().registry().view<hierro::AnimationPlayer>().begin()
  );
  player.time = 0.f;
  player.playing = false;
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto rest_pose, render->get_renderer().readback_image(color));
  size_t changed_pixels = 0;
  for (size_t i = 0; i + 3 < readback.pixels.size(); i += 4) {
    if (
      readback.pixels[i] != rest_pose.pixels[i] || readback.pixels[i + 1] != rest_pose.pixels[i + 1]
      || readback.pixels[i + 2] != rest_pose.pixels[i + 2]
    ) {
      ++changed_pixels;
    }
  }
  test::check(
    changed_pixels > 8,
    "GPU skinning deforms the rendered mesh as the animation advances"
  );

  const auto& draws = app.world().resource<hierro::FrameDraws>();
  bool skinned = false;
  bool static_mesh = false;
  for (const auto& draw : draws.all_items) {
    if (draw.joint_matrices.size() == 2) {
      skinned = true;
    } else if (draw.joint_matrices.empty()) {
      static_mesh = true;
    }
  }
  test::check(skinned, "skinned draw reaches the render graph");
  test::check(static_mesh, "static draw keeps an empty joint array alongside skinned draws");
  return hierro::Ok();
}

hierro::Status run_secondary_camera_skinning() {
  const auto asset = write_skin_asset();
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.25f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::AnimationPlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  forward.hdr_target = false;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  hierro::SecondaryCameraConfig secondary;
  secondary.targets.push_back(
    hierro::SecondaryCameraTargetSpec {
      .image_name = "camera.pip",
      .extent = { 64, 64 },
      .format = hierro::Format::eR8G8B8A8Srgb,
      .draw_skybox = false,
    }
  );
  app.add_plugin<hierro::SecondaryCameraPlugin>(secondary);
  app.add_system(hierro::Stage::Startup, [asset](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera {}
    );
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera::offscreen("camera.pip", { 64, 64 })
    );
    hierro::DirectionalLight light;
    light.direction = { -0.3f, -1.f, -0.2f };
    light.intensity = 3.f;
    light.cast_shadows = false;
    world.spawn(light);
    world.spawn(hierro::Transform {}, hierro::SceneRoot { asset.gltf, true });
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  const auto& secondary_targets = app.world().resource<hierro::SecondaryCameraTargets>();
  test::check(
    !secondary_targets.targets.empty()
      && secondary_targets.targets.front().color != hierro::ImageId{},
    "secondary camera skinning publishes its typed render target"
  );
  const auto pip_image = secondary_targets.targets.front().color;
  HIERRO_ASSIGN_OR_RETURN(auto opaque_pose, render->get_renderer().readback_image(pip_image));

  auto& player = app.world().registry().get<hierro::AnimationPlayer>(
    *app.world().registry().view<hierro::AnimationPlayer>().begin()
  );
  player.time = 0.f;
  player.playing = false;
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto rest_pose, render->get_renderer().readback_image(pip_image));
  size_t changed_pixels = 0;
  for (size_t i = 0; i + 3 < opaque_pose.pixels.size(); i += 4) {
    if (
      opaque_pose.pixels[i] != rest_pose.pixels[i]
      || opaque_pose.pixels[i + 1] != rest_pose.pixels[i + 1]
      || opaque_pose.pixels[i + 2] != rest_pose.pixels[i + 2]
    ) {
      ++changed_pixels;
    }
  }
  test::check(
    changed_pixels > 8,
    "secondary camera renders deformed skinned mesh without null joint-matrix reads"
  );

  // Also exercise the secondary camera's alpha-blended batch with a skinned draw.
  auto& materials = app.world().resource<hierro::Assets<hierro::StandardMaterial>>();
  for (const auto entity :
       app.world().registry().view<hierro::SkinnedMesh, hierro::MeshRenderer>()) {
    const auto& mesh_renderer = app.world().registry().get<hierro::MeshRenderer>(entity);
    if (auto* material = materials.get(mesh_renderer.material); material) {
      material->alpha_mode = hierro::AlphaMode::Blend;
      material->base_color.a = 0.6f;
    }
  }
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_ASSIGN_OR_RETURN(auto blend_pose, render->get_renderer().readback_image(pip_image));
  bool blend_non_black = false;
  for (size_t i = 0; i + 2 < blend_pose.pixels.size(); i += 4) {
    if (
      blend_pose.pixels[i] != 0 || blend_pose.pixels[i + 1] != 0 || blend_pose.pixels[i + 2] != 0
    ) {
      blend_non_black = true;
      break;
    }
  }
  test::check(blend_non_black, "secondary camera renders alpha-blended skinned meshes");
  return hierro::Ok();
}

} // namespace

int suite_animation() {
  HIERRO_EXIT_IF_ERROR(run_parse());
  HIERRO_EXIT_IF_ERROR(run_skin_lifecycle_and_crossfade());
  HIERRO_EXIT_IF_ERROR(run_headless_skinning(false));
  HIERRO_EXIT_IF_ERROR(run_headless_skinning(true));
  HIERRO_EXIT_IF_ERROR(run_secondary_camera_skinning());
  return 0;
}
