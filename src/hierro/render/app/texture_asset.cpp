#include "hierro/render/app/texture_asset.hpp"
#include "hierro/core/asset/asset_server.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/rhi/texture.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <stb_image.h>

namespace hierro {
namespace {
  struct TextureAssetCpu {
    std::filesystem::path path;
    uint32_t width = 0;
    uint32_t height = 0;
    Format format = Format::eUndefined;
    std::vector<uint8_t> pixels;
  };

  std::string extension_lower(const std::filesystem::path& path) {
    auto extension = path.extension().string();
    if (!extension.empty() && extension.front() == '.') {
      extension.erase(extension.begin());
    }
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return extension;
  }

  uint64_t next_texture_asset_id() {
    static std::atomic<uint64_t> next { 0 };
    return next.fetch_add(1, std::memory_order_relaxed);
  }

  hierro::StatusOr<TextureAssetCpu> decode_texture(const std::filesystem::path& path) {
    const std::string extension = extension_lower(path);
    TextureAssetCpu result;
    result.path = path;
    if (extension == "hdr") {
      int width = 0;
      int height = 0;
      int channels = 0;
      auto* pixels = stbi_loadf(path.string().c_str(), &width, &height, &channels, STBI_rgb_alpha);
      if (!pixels) {
        return hierro::IoError(
          "TextureAsset: failed to decode " + path.string() + ": "
          + std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown")
        );
      }
      std::unique_ptr<float, decltype(&stbi_image_free)> guard(pixels, &stbi_image_free);
      if (width <= 0 || height <= 0) {
        return hierro::InvalidArgument("TextureAsset: invalid HDR dimensions");
      }
      result.width = static_cast<uint32_t>(width);
      result.height = static_cast<uint32_t>(height);
      result.format = Format::eR32G32B32A32F;
      const size_t byte_count = size_t(result.width) * result.height * 4u * sizeof(float);
      result.pixels.resize(byte_count);
      std::memcpy(result.pixels.data(), pixels, byte_count);
      return result;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    auto* pixels = stbi_load(path.string().c_str(), &width, &height, &channels, STBI_rgb_alpha);
    if (!pixels) {
      return hierro::IoError(
        "TextureAsset: failed to decode " + path.string() + ": "
        + std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown")
      );
    }
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> guard(pixels, &stbi_image_free);
    if (width <= 0 || height <= 0) {
      return hierro::InvalidArgument("TextureAsset: invalid image dimensions");
    }
    result.width = static_cast<uint32_t>(width);
    result.height = static_cast<uint32_t>(height);
    result.format = Format::eR8G8B8A8Srgb;
    const size_t byte_count = size_t(result.width) * result.height * 4u;
    result.pixels.assign(pixels, pixels + byte_count);
    return result;
  }

  hierro::StatusOr<TextureAsset>
  commit_texture(World& world, TextureAssetCpu&& payload, Handle<TextureAsset> handle) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("TextureAsset commit requires RenderDevice");
    }
    auto& resources = render->resources();
    auto* assets = world.try_resource<Assets<TextureAsset>>();
    TextureAsset* previous = assets ? assets->get(handle) : nullptr;
    if (previous && previous->handle.valid()) {
      auto* texture = resources.get(previous->handle);
      if (
        texture && texture->info().width == payload.width
        && texture->info().height == payload.height && texture->info().format == payload.format
        && texture->update_texture(payload.pixels).has_value()
      ) {
        return TextureAsset {
          previous->handle, payload.width, payload.height, payload.format, payload.path,
        };
      }
    }

    const auto name = "asset:texture:" + std::to_string(next_texture_asset_id()) + ":"
      + payload.path.filename().string();
    const TextureDesc desc {
      payload.width, payload.height, payload.format, payload.pixels.data(), TextureFilter::eLinear,
    };
    auto created = resources.create_texture(name, desc, false);
    if (!created) {
      hierro::log::error(
        "asset",
        "failed to upload texture {}: {}",
        payload.path.string(),
        created.error().message
      );
      return std::unexpected(created.error());
    }
    resources.retain(*created);
    if (previous && previous->handle.valid()) {
      resources.release(previous->handle);
    }
    return TextureAsset { *created, payload.width, payload.height, payload.format, payload.path };
  }
} // namespace

hierro::StatusOr<Handle<TextureAsset>>
add_texture(World& world, const TextureDesc& desc, bool mipmapped) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("add_texture requires RenderDevice");
  }
  const auto name = "asset:texture:" + std::to_string(next_texture_asset_id());
  HIERRO_ASSIGN_OR_RETURN(
    auto handle,
    render->resources().create_texture(name, TextureDesc { desc.width, desc.height, desc.format,
                                                           desc.data, desc.filter },
                                       mipmapped)
  );
  const auto asset = register_texture_asset(world, handle, desc.width, desc.height, desc.format);
  if (!asset.valid()) {
    (void)render->resources().destroy(handle);
    return hierro::Internal("add_texture could not register the texture asset");
  }
  return asset;
}

Handle<TextureAsset> register_texture_asset(
  World& world,
  TextureHandle handle,
  uint32_t width,
  uint32_t height,
  Format format
) {
  if (!handle.valid()) {
    return {};
  }
  auto& assets = world.ensure_resource<Assets<TextureAsset>>();
  Handle<TextureAsset> existing {};
  assets.each([&](Handle<TextureAsset> candidate, const TextureAsset& value) {
    if (value.handle == handle) {
      existing = candidate;
    }
  });
  if (existing.valid()) {
    return existing;
  }
  if (auto* render = world.try_resource<RenderDevice>(); render) {
    render->resources().retain(handle);
  }
  return assets.add(TextureAsset { handle, width, height, format, {} });
}

TextureHandle resolve_texture_handle(const World& world, Handle<TextureAsset> handle) {
  if (!handle.valid()) {
    return {};
  }
  const auto* assets = world.try_resource<Assets<TextureAsset>>();
  const auto* asset = assets ? assets->get(handle) : nullptr;
  return asset ? asset->handle : TextureHandle {};
}

void register_texture_asset_loader(AssetServer& server) {
  server.register_loader<TextureAsset, TextureAssetCpu>(
    { ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".hdr" },
    [](const std::filesystem::path& path) -> hierro::StatusOr<TextureAssetCpu> {
      return decode_texture(path);
    },
    [](World& world, TextureAssetCpu&& payload, Handle<TextureAsset> handle)
      -> hierro::StatusOr<TextureAsset> {
      return commit_texture(world, std::move(payload), handle);
    }
  );
}

} // namespace hierro
