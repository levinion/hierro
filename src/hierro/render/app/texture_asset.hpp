#pragma once

#include "hierro/core/asset/handle.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include <cstdint>
#include <filesystem>

namespace hierro {

class AssetServer;
class World;
struct TextureDesc;

struct TextureAsset {
  TextureHandle handle {};
  uint32_t width = 0;
  uint32_t height = 0;
  Format format = Format::eUndefined;
  std::filesystem::path path {};
};

// Creates a GPU texture and registers it in Assets<TextureAsset>. The returned
// handle is interchangeable with handles produced by AssetServer::load.
hierro::StatusOr<Handle<TextureAsset>>
add_texture(World& world, const TextureDesc& desc, bool mipmapped = false);

// Wraps an existing low-level texture as an asset. The asset keeps one GPU
// reference alive; registering the same TextureHandle twice returns the
// existing asset instead of retaining it again.
Handle<TextureAsset> register_texture_asset(
  World& world,
  TextureHandle handle,
  uint32_t width = 0,
  uint32_t height = 0,
  Format format = Format::eUndefined
);

// Resolves the latest GPU texture behind an asset handle. Returns an empty
// handle while the asset is loading or when it is not registered.
TextureHandle resolve_texture_handle(const World& world, Handle<TextureAsset> handle);

// Registers the asynchronous TextureAsset loader. Decoding stays entirely in
// the worker thread; GPU upload happens during AssetServer commit.
void register_texture_asset_loader(AssetServer& server);

} // namespace hierro
