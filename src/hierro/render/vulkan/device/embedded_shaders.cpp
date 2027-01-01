#include "hierro/render/rhi/embedded_shaders.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>

namespace hierro {
namespace {
  std::unordered_map<std::string, std::span<const uint8_t>>& embedded_registry() {
    static std::unordered_map<std::string, std::span<const uint8_t>> registry;
    return registry;
  }

  std::optional<std::span<const uint8_t>> lookup(std::string_view logical_path) {
    auto& registry = embedded_registry();
    const auto found = registry.find(std::string(logical_path));
    if (found == registry.end()) {
      return std::nullopt;
    }
    return found->second;
  }
} // namespace

void register_embedded_shader(std::string_view logical_path, std::span<const uint8_t> spv) {
  if (!logical_path.empty() && !spv.empty()) {
    embedded_registry().insert_or_assign(std::string(logical_path), spv);
  }
}

std::optional<std::span<const uint8_t>> find_embedded_shader(std::string_view logical_path) {
  if (logical_path.empty()) {
    return std::nullopt;
  }
  if (auto found = lookup(logical_path); found) {
    return found;
  }
  const std::filesystem::path path(logical_path);
  const std::string basename = path.filename().string();
  if (!basename.empty()) {
    return lookup("shaders/" + basename);
  }
  return std::nullopt;
}

} // namespace hierro
