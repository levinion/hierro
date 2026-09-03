#pragma once
#include <vulkan/vulkan.hpp>
#include "hierro/types.hpp"

namespace hierro {
// Format <-> vk::Format
vk::Format to_vk(Format f);
Format from_vk(vk::Format f);

// Samples <-> vk::SampleCountFlagBits
vk::SampleCountFlagBits to_vk(Samples s);
Samples from_vk(vk::SampleCountFlagBits s);

bool is_depth_vk_format(vk::Format f);
} // namespace hierro
