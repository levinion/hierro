#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/resource_id.hpp"
#include <array>
#include <filesystem>
#include <string_view>

namespace hierro {

struct MeshRenderConfig {
  std::filesystem::path shader_path = "shaders/hierro_scene_mesh.spv";
  std::array<float, 4> clear_color { 0.04f, 0.05f, 0.08f, 1.f };
  ImageId target = SWAPCHAIN_ID;
  bool create_depth = true;
  uint32_t shadow_map_size = 2048;
  bool enable_shadows = true;
  std::filesystem::path shadow_shader_path = "shaders/hierro_scene_shadow.spv";
  std::filesystem::path skybox_shader_path = "shaders/hierro_scene_skybox.spv";
  bool enable_skybox = true;
};

class MeshRenderPlugin final: public Plugin {
public:
  explicit MeshRenderPlugin(MeshRenderConfig config = {});

  std::string_view name() const override;
  hierro::Status build(App& app) override;

private:
  MeshRenderConfig config_;
};

} // namespace hierro
