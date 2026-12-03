#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/window/window.hpp"
#include <optional>
#include <string_view>

namespace hierro {

class WindowPlugin final: public Plugin {
public:
  explicit WindowPlugin(WindowConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  hierro::Status build(App& app) override;

private:
  WindowConfig config_;
  Extent2D last_extent_ {};
};

} // namespace hierro
