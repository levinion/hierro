#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/render/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>

namespace hierro {

struct Bloom {
  bool enabled = true;
  float intensity = 0.04f;
  float threshold = 1.0f;

  bool operator==(const Bloom&) const = default;
};

struct PostProcess {
  bool enabled = true;
  float exposure = 1.0f;
  float radial_blur_strength = 0.f;
  glm::vec2 radial_blur_center { 0.5f, 0.5f };
  float vignette_strength = 0.f;
  float vignette_softness = 0.45f;
  glm::vec3 vignette_color { 0.f, 0.f, 0.f };

  bool operator==(const PostProcess&) const = default;
};

struct PostProcessConfig {
  bool enable_bloom = true;
  std::string input_color_name = std::string(graph_slots::kHdrColor);
  ImageId output_target = SWAPCHAIN_ID;
  std::string output_color_name = std::string(graph_slots::kPostOutput);
  std::filesystem::path bloom_shader_path = "shaders/hierro_scene_bloom.spv";
  std::filesystem::path tonemap_shader_path = "shaders/hierro_scene_tonemap.spv";
};

class PostProcessPlugin final: public Plugin {
public:
  explicit PostProcessPlugin(PostProcessConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  PostProcessConfig config_;
};

} // namespace hierro
