#pragma once

#include "hierro/core/status.hpp"
#include <string_view>

namespace hierro {

class App;

class Plugin {
public:
  virtual ~Plugin() = default;
  virtual std::string_view name() const = 0;
  virtual hierro::Status build(App& app) = 0;
};

} // namespace hierro
