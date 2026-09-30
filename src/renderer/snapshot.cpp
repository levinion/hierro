#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/status.hpp"
#include <cstring>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

namespace hierro {

template<typename T>
struct ReadbackTraits;

template<>
struct ReadbackTraits<uint8_t> {
  static hierro::StatusOr<uint32_t> bytes_per_pixel(vk::Format format) {
    switch (format) {
      case vk::Format::eR8G8B8A8Unorm:
      case vk::Format::eR8G8B8A8Srgb:
      case vk::Format::eB8G8R8A8Unorm:
      case vk::Format::eB8G8R8A8Srgb:
        return 4;
      default:
        return hierro::Unsupported(
          "readback<uint8_t>: unsupported image format " + std::to_string((int)format)
          + " (need 8-bit RGBA/BGRA)"
        );
    }
  }

  static std::vector<uint8_t> decode(const uint8_t* bytes, size_t count, uint32_t bytes_per_pixel) {
    return std::vector<uint8_t>(bytes, bytes + count * bytes_per_pixel);
  }
};

// Half-float decode without an OpenEXR dependency.
static float half_to_float(uint16_t h) {
  uint32_t sign = uint32_t(h & 0x8000u) << 16;
  uint32_t exp = (h >> 10) & 0x1Fu;
  uint32_t mant = h & 0x3FFu;
  uint32_t bits;
  if (exp == 0) {
    if (mant == 0) {
      bits = sign;
    } else { // subnormal: normalise into a float
      exp = 127 - 15 + 1;
      while ((mant & 0x400u) == 0) {
        mant <<= 1;
        exp--;
      }
      mant &= 0x3FFu;
      bits = sign | (exp << 23) | (mant << 13);
    }
  } else if (exp == 31) {
    bits = sign | 0x7F800000u | (mant << 13);
  } else {
    bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
  }
  float out;
  std::memcpy(&out, &bits, sizeof(out));
  return out;
}

template<>
struct ReadbackTraits<float> {
  static hierro::StatusOr<uint32_t> bytes_per_pixel(vk::Format format) {
    switch (format) {
      case vk::Format::eR32G32B32A32Sfloat:
        return 16;
      case vk::Format::eR16G16B16A16Sfloat:
        return 8;
      default:
        return hierro::Unsupported(
          "readback<float>: unsupported image format " + std::to_string((int)format)
          + " (need RGBA32F or RGBA16F)"
        );
    }
  }

  static std::vector<float> decode(const uint8_t* bytes, size_t count, uint32_t bytes_per_pixel) {
    std::vector<float> out(count * 4, 0.f);
    if (bytes_per_pixel == 16) {
      std::memcpy(out.data(), bytes, count * 16);
    } else {
      auto* halfs = reinterpret_cast<const uint16_t*>(bytes);
      for (size_t i = 0; i < out.size(); i++) {
        out[i] = half_to_float(halfs[i]);
      }
    }
    return out;
  }
};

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

template<typename T>
hierro::StatusOr<std::vector<std::vector<T>>>
Renderer::readback_impl(std::span<const ImageId> ids) {
  if (ids.empty()) {
    return hierro::InvalidArgument("readback: no images selected");
  }
  // Conservatively align image-to-buffer copy offsets to 256B.
  constexpr vk::DeviceSize kAlignment = 256;

  struct Copy {
    ImageId id;
    Image* image = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytes_per_pixel = 0;
    vk::DeviceSize offset = 0;
  };

  std::vector<Copy> copies;
  copies.reserve(ids.size());
  vk::DeviceSize total = 0;
  for (auto id : ids) {
    auto* image = this->render_graph->image_of(id);
    if (!image) {
      return hierro::NotFound(
        "readback: " + this->render_graph->describe(id)
        + " not allocated yet (call render_frame() first?)"
      );
    }
    if (!this->render_graph->is_initialized(id)) {
      return hierro::FailedPrecondition(
        "readback: " + this->render_graph->describe(id) + " has never been written"
      );
    }
    ASSIGN_OR_RETURN(
      auto bytes_per_pixel,
      ReadbackTraits<T>::bytes_per_pixel(image->image_view_info.format)
    );
    ASSIGN_OR_RETURN(auto extent, this->image_extent(id));
    const auto max_size = std::numeric_limits<vk::DeviceSize>::max();
    if (vk::DeviceSize(extent.width) > max_size / extent.height) {
      return hierro::ResourceExhausted("readback: image pixel count overflows VkDeviceSize");
    }
    const vk::DeviceSize pixels = vk::DeviceSize(extent.width) * extent.height;
    if (pixels > max_size / bytes_per_pixel || total > max_size - (kAlignment - 1)) {
      return hierro::ResourceExhausted("readback: staging size overflows VkDeviceSize");
    }
    total = (total + kAlignment - 1) / kAlignment * kAlignment;
    const vk::DeviceSize copy_size = pixels * bytes_per_pixel;
    if (copy_size > max_size - total) {
      return hierro::ResourceExhausted("readback: staging size overflows VkDeviceSize");
    }
    copies.push_back(Copy { id, image, extent.width, extent.height, bytes_per_pixel, total });
    total += copy_size;
  }

  ASSIGN_OR_RETURN(
    auto staging,
    this->staging_buffer(total, StagingPurpose::eReadback)
  );
  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
  std::vector<vk::ImageMemoryBarrier2> barriers;
  barriers.reserve(copies.size());
  std::unordered_set<ImageId> barrier_ids;
  const RenderGraph::ImageTracingState transfer_read {
    vk::PipelineStageFlagBits2::eTransfer,
    vk::AccessFlagBits2::eTransferRead,
    vk::ImageLayout::eTransferSrcOptimal,
  };
  for (auto& copy : copies) {
    if (!barrier_ids.insert(copy.id).second) {
      continue; // Multiple output planes can read the same image; barrier it once.
    }
    auto state_it = this->render_graph->current_image_states_.find(copy.id);
    RenderGraph::ImageTracingState current =
      state_it == this->render_graph->current_image_states_.end()
      ? RenderGraph::ImageTracingState {}
      : state_it->second;
    if (
      auto barrier = RenderGraph::transition_barrier(
        current,
        transfer_read,
        copy.image->image,
        vk::ImageSubresourceRange { vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 },
        vk::PipelineStageFlagBits2::eTopOfPipe
      )
    ) {
      barriers.push_back(*barrier);
    }
  }
  if (!barriers.empty()) {
    command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barriers));
  }
  for (auto& copy : copies) {
    auto region = vk::BufferImageCopy()
                    .setBufferOffset(copy.offset)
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
                    .setImageExtent({ copy.width, copy.height, 1 });
    command_buffer.copyImageToBuffer(
      copy.image->image,
      vk::ImageLayout::eTransferSrcOptimal,
      staging.buffer->buffer,
      region
    );
  }
  const auto host_read = vk::BufferMemoryBarrier2()
                           .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                           .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                           .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
                           .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
                           .setBuffer(staging.buffer->buffer)
                           .setOffset(0)
                           .setSize(total);
  command_buffer.pipelineBarrier2(vk::DependencyInfo().setBufferMemoryBarriers(host_read));
  RETURN_IF_ERROR(this->end_single_time_commands(std::move(command_buffer)));
  for (auto& copy : copies) {
    this->render_graph->current_image_states_[copy.id] = transfer_read;
  }
  // No-op on coherent memory.
  RETURN_IF_ERROR(staging.buffer->invalidate());

  auto mapped = staging.buffer->mapped();
  std::vector<std::vector<T>> planes;
  planes.reserve(copies.size());
  for (auto& copy : copies) {
    planes.push_back(
      ReadbackTraits<T>::decode(
        mapped.data() + copy.offset,
        size_t(copy.width) * copy.height,
        copy.bytes_per_pixel
      )
    );
  }
  return planes;
}

template<>
hierro::StatusOr<std::vector<std::vector<uint8_t>>>
Renderer::readback_all<uint8_t>(std::span<const ImageId> ids) {
  return this->readback_impl<uint8_t>(ids);
}

template<>
hierro::StatusOr<std::vector<std::vector<float>>>
Renderer::readback_all<float>(std::span<const ImageId> ids) {
  return this->readback_impl<float>(ids);
}

template<>
hierro::StatusOr<std::vector<uint8_t>> Renderer::readback<uint8_t>(ImageId id) {
  const ImageId ids[] = { id };
  ASSIGN_OR_RETURN(auto planes, this->readback_impl<uint8_t>(std::span<const ImageId>(ids, 1)));
  return std::move(planes.front());
}

template<>
hierro::StatusOr<std::vector<float>> Renderer::readback<float>(ImageId id) {
  const ImageId ids[] = { id };
  ASSIGN_OR_RETURN(auto planes, this->readback_impl<float>(std::span<const ImageId>(ids, 1)));
  return std::move(planes.front());
}

hierro::Status Renderer::render_frame() {
  if (this->is_headless()) {
    return this->render_once();
  }
  return this->present_frame();
}

hierro::StatusOr<Snapshot> Renderer::snapshot(ImageId id) {
  ASSIGN_OR_RETURN(auto pixels, this->readback<uint8_t>(id));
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
  snap.format = from_vk(img->image_view_info.format);
  return snap;
}
} // namespace hierro
