#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/types.hpp"
#include "hierro/render/resource_id.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace hierro {

struct ForwardPbrConfig {
  std::filesystem::path shader_path = "shaders/hierro_scene_mesh.spv";
  std::array<float, 4> clear_color { 0.04f, 0.05f, 0.08f, 1.f };
  ImageId target = SWAPCHAIN_ID;
  bool create_depth = true;
  bool hdr_target = true;
  Format hdr_format = Format::eR16G16B16A16F;
  SampleCount samples = SampleCount::e1;
  std::string shadow_input_prefix = "scene.shadow_map";
  std::string color_output_name = std::string(graph_slots::kHdrColor);
  std::string depth_output_name = std::string(graph_slots::kMainDepth);
};

class ForwardPbrPlugin final: public Plugin {
public:
  explicit ForwardPbrPlugin(ForwardPbrConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  ForwardPbrConfig config_;
};

} // namespace hierro
