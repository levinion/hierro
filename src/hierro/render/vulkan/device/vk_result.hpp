#pragma once
#include <vulkan/vulkan.hpp>
#include "hierro/core/base/status.hpp"

namespace hierro {

inline Status vk_check(vk::Result result) {
  if (result == vk::Result::eSuccess) {
    return Ok();
  }
  return DeviceError(vk::to_string(result));
}

template<typename T>
auto vk_try(T&& res_val) {
  using ValueType = std::remove_cvref_t<decltype(res_val.value)>;
  if (res_val.result == vk::Result::eSuccess) {
    return StatusOr<ValueType>(std::forward<T>(res_val).value);
  }
  return StatusOr<ValueType>(
    std::unexpected(Error { Code::DeviceError, vk::to_string(res_val.result) })
  );
}

} // namespace hierro

#define VK_RETURN_IF_ERROR(expr) HIERRO_RETURN_IF_ERROR(::hierro::vk_check(expr))

#define VK_ASSIGN_OR_RETURN(lhs, rexpr) HIERRO_ASSIGN_OR_RETURN(lhs, ::hierro::vk_try(rexpr))
