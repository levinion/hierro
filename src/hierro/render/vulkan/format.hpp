#pragma once
#include <vulkan/vulkan.hpp>
#include "hierro/core/types.hpp"

namespace hierro {
vk::Format to_vk(Format f);
Format from_vk(vk::Format f);

bool is_depth_vk_format(vk::Format f);
bool has_stencil_vk_format(vk::Format f);
} // namespace hierro
