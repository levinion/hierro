#pragma once

#include "hierro/core/handle.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>

namespace hierro {

class AssetServer;

struct TextureAsset {
  TextureHandle handle {};
  uint32_t width = 0;
  uint32_t height = 0;
  Format format = Format::eUndefined;
  std::filesystem::path path {};
};

// Registers the asynchronous TextureAsset loader. Decoding stays entirely in
// the worker thread; GPU upload happens during AssetServer commit.
void register_texture_asset_loader(AssetServer& server);

} // namespace hierro
