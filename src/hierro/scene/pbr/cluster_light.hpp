#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include <cstdint>
#include <memory>
#include <string_view>

namespace hierro {

struct ClusteredLightSettings {
  bool enabled = true;
};

class ClusteredLightPlugin final: public Plugin {
public:
  ClusteredLightPlugin();
  ~ClusteredLightPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
