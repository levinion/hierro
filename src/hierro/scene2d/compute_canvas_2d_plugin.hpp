#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/types.hpp"
#include "hierro/render/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace hierro {

struct ComputeCanvas2dConfig {
  std::string image_name = "scene2d.compute";
  Extent2D extent { 256, 256 };
  Format format = Format::eR16G16B16A16F;
  std::filesystem::path shader_path;
  std::string entry = "compMain";
  uint32_t workgroup_x = 8;
  uint32_t workgroup_y = 8;
};

struct ComputeCanvas2dPush {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t frame_index = 0;
  uint32_t ping_pong = 0;
  uint32_t read_tex = UINT32_MAX;
  uint32_t read_samp = UINT32_MAX;
  uint32_t write_storage = UINT32_MAX;
  uint32_t pad0 = 0;
  float time = 0.f;
  float dt = 0.f;
  uint64_t user_ubo_address = 0;
};

static_assert(sizeof(ComputeCanvas2dPush) == 48);

// Optional game-owned simulation parameter buffer. The plugin reads this each
// frame and forwards its device address through the push constant.
struct ComputeCanvas2dParams {
  uint64_t user_ubo_address = 0;
};

class ComputeCanvas2dPlugin final: public Plugin {
public:
  explicit ComputeCanvas2dPlugin(ComputeCanvas2dConfig config = {});
  ~ComputeCanvas2dPlugin() override;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  ComputeCanvas2dConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
