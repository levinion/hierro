#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace hierro {

// Registers a SPIR-V blob under the logical path used by PipelineDesc
// (for example "shaders/hierro_sprite_2d.spv"). The byte storage must outlive
// the registry; engine shaders use static arrays emitted by the build.
void register_embedded_shader(std::string_view logical_path, std::span<const uint8_t> spv);

// Looks up an embedded blob. Exact logical paths win; a failing lookup also
// tries the file name under "shaders/" so engine defaults remain portable.
std::optional<std::span<const uint8_t>> find_embedded_shader(std::string_view logical_path);

} // namespace hierro
