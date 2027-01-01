#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include <filesystem>
#include <string>
#include <string_view>

namespace hierro {

struct TransparentPbrSettings {
  bool enabled = true;
};

struct TransparentPbrConfig {
  std::filesystem::path shader_path = "shaders/hierro_scene_mesh.spv";
};

class TransparentPbrPlugin final: public Plugin {
public:
  explicit TransparentPbrPlugin(TransparentPbrConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  TransparentPbrConfig config_;
};

} // namespace hierro
