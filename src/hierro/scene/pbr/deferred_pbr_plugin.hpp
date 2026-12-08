#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/types.hpp"
#include "hierro/core/handle.hpp"
#include "hierro/render/resource_id.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace hierro {

enum class ExternalNormalSpace : uint8_t { World = 0, View = 1 };
enum class ExternalDepthMode : uint8_t { Ndc01 = 0, LinearView = 1 };

struct ExternalGBufferInput {
  bool enabled = false;
  bool replace_scene_geometry = true;
  TextureHandle albedo_metallic {};
  TextureHandle normal_roughness {};
  TextureHandle emissive_mask {};
  TextureHandle depth {};
  ExternalNormalSpace normal_space = ExternalNormalSpace::World;
  bool normal_packed_01 = false;
  ExternalDepthMode depth_mode = ExternalDepthMode::Ndc01;
  float depth_near = 0.1f;
  float depth_far = 100.f;
  float default_metallic = 0.f;
  float default_roughness = 0.5f;
};

struct DeferredPbrConfig {
  std::filesystem::path gbuffer_shader_path = "shaders/hierro_scene_gbuffer.spv";
  std::filesystem::path lighting_shader_path = "shaders/hierro_scene_deferred_lighting.spv";
  std::filesystem::path external_gbuffer_shader_path = "shaders/hierro_scene_gbuffer_inject.spv";
  std::array<float, 4> clear_color { 0.04f, 0.05f, 0.08f, 1.f };
  ImageId target = SWAPCHAIN_ID;
  bool hdr_target = true;
  Format hdr_format = Format::eR16G16B16A16F;
  std::string shadow_input_prefix = "scene.shadow_map";
  std::string color_output_name = std::string(graph_slots::kHdrColor);
  std::string depth_output_name = std::string(graph_slots::kMainDepth);
};

class DeferredPbrPlugin final: public Plugin {
public:
  explicit DeferredPbrPlugin(DeferredPbrConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  DeferredPbrConfig config_;
};

} // namespace hierro
