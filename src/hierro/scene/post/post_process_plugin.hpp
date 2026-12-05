#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/render/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace hierro {

struct Bloom {
  bool enabled = true;
  float intensity = 0.04f;
  float threshold = 1.0f;

  bool operator==(const Bloom&) const = default;
};

struct PostProcessSettings {
  float exposure = 1.0f;
  bool bloom_enabled = true;
  float bloom_threshold = 1.0f;
  float bloom_soft_knee = 0.5f;
  float bloom_intensity = 0.12f;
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
  std::unordered_map<uint32_t, Bloom> synced_bloom_;
};

} // namespace hierro
