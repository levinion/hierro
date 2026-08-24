#include "hierro/renderer/pass.hpp"

namespace hierro {

Pass::Pass(std::string& name) : name(name) {}

std::unique_ptr<Pass> Pass::init(std::string& name) {
  return std::make_unique<Pass>(name);
}

Pass& Pass::execute(
  std::function<
    absl::Status(vk::raii::CommandBuffer& command_buffer, Context* ctx)>&&
    callback
) {
  this->callback = std::move(callback);
  return *this;
}

} // namespace hierro
