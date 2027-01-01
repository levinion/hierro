#include "hierro/render/rhi/context.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/render/rhi/pipeline.hpp"
#include "hierro/core/base/status.hpp"
#include <algorithm>

namespace hierro {

std::unique_ptr<RenderContext> RenderContextInternal::create(
  vk::raii::CommandBuffer& command_buffer,
  Renderer& renderer,
  hierro::Extent2D extent,
  std::span<Image*> images,
  hierro::Format target_format,
  hierro::Rect2D render_area,
  hierro::SampleCount target_samples
) {
  auto impl = std::make_unique<RenderContext::Impl>();
  impl->cmd = &command_buffer;
  impl->renderer = &renderer;
  impl->extent = extent;
  impl->images = images;
  impl->target_format = target_format;
  impl->render_area = render_area;
  impl->target_samples = target_samples;
  return std::unique_ptr<RenderContext>(new RenderContext(std::move(impl)));
}

RenderContext::Impl& RenderContextInternal::get(RenderContext& context) {
  return *context.impl_;
}

const RenderContext::Impl& RenderContextInternal::get(const RenderContext& context) {
  return *context.impl_;
}

hierro::StatusOr<Image*> RenderContextInternal::get_image(RenderContext& context, ImageId id) {
  auto& impl = *context.impl_;
  if (id.id >= impl.images.size() || impl.images[id.id] == nullptr) {
    return hierro::NotFound("cannot find image " + std::to_string(id.id));
  }
  return impl.images[id.id];
}

RenderContext::RenderContext(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

RenderContext::~RenderContext() = default;

RenderContext::RenderContext(RenderContext&&) noexcept = default;

RenderContext& RenderContext::operator=(RenderContext&&) noexcept = default;

hierro::Extent2D RenderContext::extent() const {
  return this->impl_->extent;
}

hierro::Extent2D RenderContext::pass_extent() const {
  return this->impl_->extent;
}

float RenderContext::aspect_ratio() const {
  return this->impl_->extent.height == 0
    ? 1.f
    : float(this->impl_->extent.width) / float(this->impl_->extent.height);
}

hierro::Format RenderContext::target_format() const {
  return this->impl_->target_format;
}

hierro::SampleCount RenderContext::target_samples() const {
  return this->impl_->target_samples;
}

hierro::Rect2D RenderContext::render_area() const {
  return this->impl_->render_area;
}

uint64_t RenderContext::frame_serial() const {
  return RendererInternal::scheduler(*this->impl_->renderer).next_submit_serial();
}

hierro::Status RenderContext::bind_pipeline(Pipeline* pipeline) {
  if (!pipeline) {
    return hierro::InvalidArgument("bind_pipeline: null pipeline");
  }
  auto& native = PipelineInternal::get(*pipeline);
  if (*native.pipeline == VK_NULL_HANDLE) {
    return hierro::NotInitialized("bind_pipeline: pipeline handle is null");
  }
  auto bind_point =
    native.is_compute ? vk::PipelineBindPoint::eCompute : vk::PipelineBindPoint::eGraphics;
  this->impl_->cmd->bindPipeline(bind_point, native.pipeline);
  RendererInternal::on_bind_pipeline(*this->impl_->renderer, *this->impl_->cmd, bind_point);
  return hierro::Ok();
}

void RenderContext::set_scissor(int32_t x, int32_t y, uint32_t width, uint32_t height) {
  const auto extent = this->impl_->extent;
  const int64_t left = std::clamp<int64_t>(x, 0, extent.width);
  const int64_t top = std::clamp<int64_t>(y, 0, extent.height);
  const int64_t right = std::clamp<int64_t>(int64_t(x) + int64_t(width), 0, extent.width);
  const int64_t bottom = std::clamp<int64_t>(int64_t(y) + int64_t(height), 0, extent.height);
  const vk::Rect2D rect(
    { static_cast<int32_t>(left), static_cast<int32_t>(top) },
    { static_cast<uint32_t>(std::max<int64_t>(right - left, 0)),
      static_cast<uint32_t>(std::max<int64_t>(bottom - top, 0)) }
  );
  this->impl_->cmd->setScissor(0, rect);
}

void RenderContext::push_data_bytes(const void* data, size_t size) {
  RendererInternal::push_data(*this->impl_->renderer, *this->impl_->cmd, data, size);
}

hierro::StatusOr<GpuAddress>
RenderContext::upload_transient(const void* data, size_t size, size_t align) {
  return RendererInternal::alloc_transient(*this->impl_->renderer, data, size, align);
}

hierro::Status RenderContext::host_read(Buffer& buffer) {
  auto& internal = BufferInternalAccess::get(buffer).buffer;
  if (!internal) {
    return hierro::NotInitialized("host_read: buffer is not initialized");
  }
  const auto barrier =
    vk::BufferMemoryBarrier2()
      .setSrcStageMask(
        vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eTransfer
        | vk::PipelineStageFlagBits2::eAllGraphics
      )
      .setSrcAccessMask(vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eTransferWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
      .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
      .setBuffer(internal->buffer)
      .setOffset(0)
      .setSize(internal->size());
  this->impl_->cmd->pipelineBarrier2(vk::DependencyInfo().setBufferMemoryBarriers(barrier));
  return hierro::Ok();
}

hierro::Status RenderContext::begin_occlusion_query(uint32_t query_index) {
  return RendererInternal::scheduler(*this->impl_->renderer).begin_occlusion_query(query_index);
}

hierro::Status RenderContext::end_occlusion_query(uint32_t query_index) {
  return RendererInternal::scheduler(*this->impl_->renderer).end_occlusion_query(query_index);
}

hierro::StatusOr<SampledImage> RenderContext::sampled(ImageId id) {
  return RendererInternal::sampled(*this->impl_->renderer, id);
}

hierro::StatusOr<uint32_t> RenderContext::storage(ImageId id) {
  return RendererInternal::storage(*this->impl_->renderer, id);
}

hierro::StatusOr<uint32_t> RenderContext::sampler(Sampler preset) {
  return RendererInternal::get_sampler(*this->impl_->renderer, preset);
}

void RenderContext::draw(
  uint32_t vertex_count,
  uint32_t instance_count,
  uint32_t first_vertex,
  uint32_t first_instance
) {
  this->impl_->cmd->draw(vertex_count, instance_count, first_vertex, first_instance);
}

void RenderContext::draw_indirect(
  const Buffer& buffer,
  uint64_t offset,
  uint32_t draw_count,
  uint32_t stride
) {
  if (draw_count == 0) {
    return;
  }
  const auto& internal = BufferInternalAccess::get(buffer).buffer;
  if (!internal) {
    return;
  }
  const uint64_t command_bytes = uint64_t(sizeof(DrawIndirectCommand));
  if (stride < command_bytes || (stride % 4u) != 0u) {
    return;
  }
  const uint64_t capacity = internal->size();
  const uint64_t stride_bytes = stride;
  const uint64_t command_span = command_bytes + stride_bytes * uint64_t(draw_count - 1);
  if (offset > capacity || command_span > capacity - offset) {
    return;
  }
  this->impl_->cmd->drawIndirect(internal->buffer, offset, draw_count, stride);
}

void RenderContext::draw_indirect_count(
  const Buffer& buffer,
  uint64_t offset,
  const Buffer& count_buffer,
  uint64_t count_offset,
  uint32_t max_draw_count,
  uint32_t stride
) {
  if (max_draw_count == 0) {
    return;
  }
  const auto& internal = BufferInternalAccess::get(buffer).buffer;
  const auto& count_internal = BufferInternalAccess::get(count_buffer).buffer;
  if (!internal || !count_internal) {
    return;
  }
  const uint64_t command_bytes = uint64_t(sizeof(DrawIndirectCommand));
  if (stride < command_bytes || (stride % 4u) != 0u) {
    return;
  }
  const uint64_t capacity = internal->size();
  const uint64_t stride_bytes = stride;
  const uint64_t command_span = command_bytes + stride_bytes * uint64_t(max_draw_count - 1);
  if (offset > capacity || command_span > capacity - offset) {
    return;
  }
  const uint64_t count_capacity = count_internal->size();
  if (count_offset > count_capacity || sizeof(uint32_t) > count_capacity - count_offset) {
    return;
  }
  const auto& device = *RendererInternal::gpu(*this->impl_->renderer).device;
  if (device.draw_indirect_count_enabled) {
    this->impl_->cmd->drawIndirectCount(
      internal->buffer,
      offset,
      count_internal->buffer,
      count_offset,
      max_draw_count,
      stride
    );
    return;
  }
  if (device.multi_draw_indirect_enabled) {
    this->impl_->cmd->drawIndirect(internal->buffer, offset, max_draw_count, stride);
    return;
  }
  for (uint32_t i = 0; i < max_draw_count; ++i) {
    this->impl_->cmd->drawIndirect(
      internal->buffer,
      offset + uint64_t(i) * stride_bytes,
      1,
      stride
    );
  }
}

void RenderContext::dispatch(uint32_t x, uint32_t y, uint32_t z) {
  this->impl_->cmd->dispatch(x, y, z);
}

hierro::Status
RenderContext::dispatch_2d(uint32_t width, uint32_t height, uint32_t local_x, uint32_t local_y) {
  if (local_x == 0 || local_y == 0) {
    return hierro::InvalidArgument("dispatch_2d: local size must be non-zero");
  }
  this->dispatch((width + local_x - 1) / local_x, (height + local_y - 1) / local_y, 1);
  return hierro::Ok();
}

} // namespace hierro
