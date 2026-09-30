#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <array>
#include <limits>

namespace hierro {

hierro::StatusOr<Geometry> Renderer::create_geometry(MeshData parsed) {
  if (parsed.vertices.empty() || parsed.indices.empty()) {
    return hierro::InvalidArgument("create_geometry: vertices and indices must be non-empty");
  }
  if (parsed.indices.size() > std::numeric_limits<uint32_t>::max()) {
    return hierro::ResourceExhausted("create_geometry: index count exceeds uint32_t");
  }
  for (uint32_t index : parsed.indices) {
    if (index >= parsed.vertices.size()) {
      return hierro::InvalidArgument("create_geometry: index references a missing vertex");
    }
  }
  if (parsed.vertices.size() > std::numeric_limits<vk::DeviceSize>::max() / sizeof(Vertex)) {
    return hierro::ResourceExhausted("create_geometry: vertex buffer size overflows VkDeviceSize");
  }

  const vk::DeviceSize vertex_size = vk::DeviceSize(sizeof(Vertex)) * parsed.vertices.size();
  const vk::DeviceSize index_size = vk::DeviceSize(sizeof(uint32_t)) * parsed.indices.size();
  if (vertex_size > std::numeric_limits<vk::DeviceSize>::max() - 3) {
    return hierro::ResourceExhausted("create_geometry: aligned vertex size overflows VkDeviceSize");
  }
  const vk::DeviceSize index_offset = (vertex_size + 3) & ~vk::DeviceSize(3);
  if (index_offset > std::numeric_limits<vk::DeviceSize>::max() - index_size) {
    return hierro::ResourceExhausted("create_geometry: staging buffer size overflows VkDeviceSize");
  }
  const vk::DeviceSize staging_size = index_offset + index_size;

  vk::BufferUsageFlags usage =
    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;
  if (this->device->ray_query_enabled) {
    usage |= vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR;
  }

  ASSIGN_OR_RETURN(
    auto staging,
    Buffer::init(
      *this,
      vk::BufferCreateInfo().setSize(staging_size).setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  RETURN_IF_ERROR(staging->write(parsed.vertices.data(), vertex_size));
  RETURN_IF_ERROR(staging->write(index_offset, parsed.indices.data(), index_size));

  ASSIGN_OR_RETURN(
    auto vertex_buffer,
    Buffer::init_device_local(
      *this,
      vk::BufferCreateInfo()
        .setSize(vertex_size)
        .setUsage(usage | vk::BufferUsageFlagBits::eTransferDst)
    )
  );
  ASSIGN_OR_RETURN(
    auto index_buffer,
    Buffer::init_device_local(
      *this,
      vk::BufferCreateInfo()
        .setSize(index_size)
        .setUsage(usage | vk::BufferUsageFlagBits::eTransferDst)
    )
  );

  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
  const std::array copies {
    vk::BufferCopy().setSrcOffset(0).setDstOffset(0).setSize(vertex_size),
    vk::BufferCopy().setSrcOffset(index_offset).setDstOffset(0).setSize(index_size),
  };
  command_buffer.copyBuffer(staging->buffer, vertex_buffer->buffer, copies[0]);
  command_buffer.copyBuffer(staging->buffer, index_buffer->buffer, copies[1]);

  vk::PipelineStageFlags2 dst_stages =
    vk::PipelineStageFlagBits2::eAllGraphics | vk::PipelineStageFlagBits2::eComputeShader;
  vk::AccessFlags2 dst_access = vk::AccessFlagBits2::eShaderRead;
  if (this->device->ray_query_enabled) {
    dst_stages |= vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR;
    dst_access |= vk::AccessFlagBits2::eAccelerationStructureReadKHR;
  }
  const auto uploaded = vk::MemoryBarrier2()
                          .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                          .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                          .setDstStageMask(dst_stages)
                          .setDstAccessMask(dst_access);
  command_buffer.pipelineBarrier2(vk::DependencyInfo().setMemoryBarriers(uploaded));
  RETURN_IF_ERROR(this->end_single_time_commands(std::move(command_buffer)));

  return Geometry {
    std::move(vertex_buffer),
    std::move(index_buffer),
    static_cast<uint32_t>(parsed.indices.size()),
  };
}

} // namespace hierro
