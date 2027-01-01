#pragma once

#include "hierro/render/vulkan/resource/descriptor_backend.hpp"

namespace hierro {

hierro::StatusOr<std::unique_ptr<DescriptorBackend>>
create_descriptor_heap_backend(GpuContext& gpu);
hierro::StatusOr<std::unique_ptr<DescriptorBackend>> create_bindless_set_backend(GpuContext& gpu);

} // namespace hierro
