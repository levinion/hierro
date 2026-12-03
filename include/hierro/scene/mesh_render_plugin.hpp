#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/renderer/resource_id.hpp"
#include <array>
#include <filesystem>
#include <string_view>

namespace hierro {

struct MeshRenderConfig {
  std::filesystem::path shader_path = "shaders/hierro_scene_mesh.spv";
  std::array<float, 4> clear_color { 0.04f, 0.05f, 0.08f, 1.f };
  ImageId target = SWAPCHAIN_ID;
  bool create_depth = true;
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
