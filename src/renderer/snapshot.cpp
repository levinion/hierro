#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/status.hpp"
#include <cstring>
#include <string>
#include <vector>

namespace hierro {

// Only tightly-packed 8-bit 4-channel formats.
static hierro::StatusOr<uint32_t> readback_bytes_per_pixel(vk::Format format) {
  switch (format) {
    case vk::Format::eR8G8B8A8Unorm:
    case vk::Format::eR8G8B8A8Srgb:
    case vk::Format::eB8G8R8A8Unorm:
    case vk::Format::eB8G8R8A8Srgb:
      return 4;
    default:
      return hierro::Unsupported(
        "readback: unsupported image format " + std::to_string((int)format)
        + " (need 8-bit RGBA/BGRA)"
      );
  }
}

hierro::StatusOr<vk::Extent2D> Renderer::image_extent(ImageId id) {
  auto* entry = this->render_graph->find(id);
  if (!entry) {
    return hierro::NotFound(this->render_graph->describe(id) + ": missing image info");
  }
  if (entry->borrowed) {
    return hierro::FailedPrecondition("readback: '" + entry->name + "' is imported (no readback)");
  }
  uint32_t w = entry->info.extent.width;
  uint32_t h = entry->info.extent.height;
  if (w == 0 || h == 0) {
    return hierro::Internal(this->render_graph->describe(id) + ": zero extent");
  }
  return vk::Extent2D { w, h };
}

hierro::StatusOr<std::vector<uint8_t>> Renderer::readback(ImageId id) {
  auto* img = this->render_graph->image_of(id);
  if (!img) {
    return hierro::NotFound(
      "readback: " + this->render_graph->describe(id)
      + " not allocated yet (call render_frame() first?)"
    );
  }
  ASSIGN_OR_RETURN(auto bpp, readback_bytes_per_pixel(img->format));
  ASSIGN_OR_RETURN(auto ext, this->image_extent(id));
  uint32_t w = ext.width;
  uint32_t h = ext.height;
  vk::DeviceSize byte_size = vk::DeviceSize(w) * h * bpp;
  ASSIGN_OR_RETURN(
    auto staging,
    Buffer::init(
      *this,
      vk::BufferCreateInfo().setSize(byte_size).setUsage(vk::BufferUsageFlagBits::eTransferDst)
    )
  );
  ASSIGN_OR_RETURN(auto cmd, this->begin_single_time_commands());
  auto region = vk::BufferImageCopy()
                  .setBufferOffset(0)
                  .setBufferRowLength(0)
                  .setBufferImageHeight(0)
                  .setImageSubresource(
                    vk::ImageSubresourceLayers()
                      .setAspectMask(vk::ImageAspectFlagBits::eColor)
                      .setMipLevel(0)
                      .setBaseArrayLayer(0)
                      .setLayerCount(1)
                  )
                  .setImageOffset({ 0, 0, 0 })
                  .setImageExtent({ w, h, 1 });
  cmd.copyImageToBuffer(img->image, vk::ImageLayout::eGeneral, staging->buffer, region);
  RETURN_IF_ERROR(this->end_single_time_commands(std::move(cmd)));
  // Required on non-coherent memory; no-op on coherent.
  RETURN_IF_ERROR(staging->invalidate());
  std::vector<uint8_t> pixels;
  pixels.resize(static_cast<size_t>(byte_size));
  auto mapped = staging->mapped();
  memcpy(pixels.data(), mapped.data(), pixels.size());
  return pixels;
}

hierro::Status Renderer::render_frame() {
  if (this->is_headless()) {
    return this->render_once();
  }
  return this->present_frame();
}

hierro::StatusOr<Snapshot> Renderer::snapshot(ImageId id) {
  ASSIGN_OR_RETURN(auto pixels, this->readback(id));
  // Extent comes from the image itself: swapchain extent may differ (clamped).
  ASSIGN_OR_RETURN(auto ext, this->image_extent(id));
  if (pixels.size() != size_t(ext.width) * ext.height * 4) {
    return hierro::Internal("snapshot: pixel count doesn't match image extent");
  }
  auto* img = this->render_graph->image_of(id);
  if (!img) {
    return hierro::NotFound("snapshot: " + this->render_graph->describe(id) + " not allocated");
  }
  Snapshot snap;
  snap.pixels = std::move(pixels);
  snap.width = ext.width;
  snap.height = ext.height;
  snap.format = from_vk(img->format);
  return snap;
}

} // namespace hierro
