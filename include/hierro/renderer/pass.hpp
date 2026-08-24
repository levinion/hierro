#pragma once

#include <string>
#include <vector>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/context.hpp"
#include <absl/status/status.h>

namespace hierro {

class Barriers {
public:
  std::vector<std::pair<std::string, vk::ImageMemoryBarrier2>> image_barriers;
  std::vector<std::pair<std::string, vk::BufferMemoryBarrier2>> buffer_barriers;

  inline void reset() {
    this->image_barriers.clear();
    this->buffer_barriers.clear();
  }
};

class Pass {
public:
  std::string name;

  Pass(std::string& name);

  static std::unique_ptr<Pass> init(std::string& name);

  template<typename... T>
    requires(... && std::convertible_to<T, std::string>)
  Pass* read(T&&... name) {
    (this->reads.push_back(std::forward<T>(name)), ...);
    return this;
  }

  template<typename... T>
    requires(... && std::convertible_to<T, std::string>)
  Pass* write(T&&... name) {
    (this->writes.push_back(std::forward<T>(name)), ...);
    return this;
  }

  Pass& execute(
    std::function<
      absl::Status(vk::raii::CommandBuffer& command_buffer, Context* ctx)>&&
      callback
  );

private:
  friend class RenderGraph;

  Barriers barriers;
  std::vector<std::string> reads;
  std::vector<std::string> writes;
  std::function<
    absl::Status(vk::raii::CommandBuffer& command_buffer, Context* ctx)>
    callback;
};

} // namespace hierro
