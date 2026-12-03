#pragma once

#include "hierro/renderer/descriptor_backend.hpp"

namespace hierro {

hierro::StatusOr<std::unique_ptr<DescriptorBackend>>
create_descriptor_heap_backend(Renderer& renderer);
hierro::StatusOr<std::unique_ptr<DescriptorBackend>>
create_bindless_set_backend(Renderer& renderer);

} // namespace hierro
