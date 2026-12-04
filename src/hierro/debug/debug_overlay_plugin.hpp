#pragma once

#include "hierro/core/plugin.hpp"
#include <string>
#include <string_view>
#include <unordered_map>

namespace hierro {

class DebugOverlayPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  bool visible_ = true;
  std::unordered_map<std::string, float> timing_ema_;
};

} // namespace hierro
