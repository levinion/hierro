#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <string>

namespace hierro {

struct PostProcess2dSettings {
  bool enabled = true;
  bool enable_bloom = true;
  float exposure = 1.f;
  float bloom_threshold = 1.f;
  float bloom_intensity = 0.25f;
};

struct PostProcess2dConfig {
  ImageId target = SWAPCHAIN_ID;
  std::string hdr_image_name = "scene2d.hdr";
  std::string output_color_name = "scene2d.final_color";
  std::filesystem::path shader_path = "shaders/hierro_post_2d.spv";
};

class PostProcess2dPlugin final: public Plugin {
public:
  explicit PostProcess2dPlugin(PostProcess2dConfig config = {});
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;

private:
  PostProcess2dConfig config_;
};

} // namespace hierro
