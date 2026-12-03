#pragma once

#include "hierro/core/plugin.hpp"
#include <string_view>

namespace hierro {

class ScenePlugin final: public Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
