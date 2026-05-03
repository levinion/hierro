#pragma once

#include <absl/status/status_macros.h>

#include <absl/status/status.h>
#include <absl/status/statusor.h>
#include <vulkan/vulkan.hpp>

template<typename T>
auto _vk_result_to_absl_statusor(T&& res_val) {
  using ValueType = std::remove_cvref_t<decltype(res_val.value)>;

  if (res_val.result == vk::Result::eSuccess) {
    return absl::StatusOr<ValueType>(std::forward<T>(res_val).value);
  }
  return absl::StatusOr<ValueType>(
    absl::InternalError(vk::to_string(res_val.result))
  );
}

inline absl::Status _vk_result_to_absl_status(vk::Result result) {
  if (result == vk::Result::eSuccess) {
    return absl::OkStatus();
  }
  return absl::InternalError(vk::to_string(result));
}

#define VK_RETURN_IF_ERROR(expr) \
  RETURN_IF_ERROR(_vk_result_to_absl_status(expr))

#define VK_ASSIGN_OR_RETURN(expr1, expr2) \
  ASSIGN_OR_RETURN(expr1, _vk_result_to_absl_statusor(expr2))
