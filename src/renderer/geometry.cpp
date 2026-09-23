#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <limits>

namespace hierro {

hierro::StatusOr<std::unique_ptr<Buffer>>
Renderer::create_device_buffer(const void* data, vk::DeviceSize size, vk::BufferUsageFlags usage) {
  ASSIGN_OR_RETURN(
    auto staging,
    Buffer::init(
      *this,
      vk::BufferCreateInfo().setSize(size).setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  RETURN_IF_ERROR(staging->write(data, size));
  ASSIGN_OR_RETURN(
    auto device_buffer,
    Buffer::init_device_local(
      *this,
      vk::BufferCreateInfo().setSize(size).setUsage(usage | vk::BufferUsageFlagBits::eTransferDst)
    )
  );
  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
  command_buffer.copyBuffer(
    staging->buffer,
    device_buffer->buffer,
    vk::BufferCopy().setSrcOffset(0).setDstOffset(0).setSize(size)
  );
  RETURN_IF_ERROR(this->end_single_time_commands(std::move(command_buffer)));
  return device_buffer;
}

hierro::StatusOr<Geometry> Renderer::create_geometry(MeshData parsed) {
  if (parsed.vertices.empty() || parsed.indices.empty()) {
    return hierro::InvalidArgument("create_geometry: vertices and indices must be non-empty");
  }
  if (parsed.indices.size() > std::numeric_limits<uint32_t>::max()) {
    return hierro::ResourceExhausted("create_geometry: index count exceeds uint32_t");
  }

  constexpr auto usage =
    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;
  ASSIGN_OR_RETURN(
    auto vertex_buffer,
    this->create_device_buffer(
      parsed.vertices.data(),
      vk::DeviceSize(sizeof(Vertex)) * parsed.vertices.size(),
      usage
    )
  );
  ASSIGN_OR_RETURN(
    auto index_buffer,
    this->create_device_buffer(
      parsed.indices.data(),
      vk::DeviceSize(sizeof(uint32_t)) * parsed.indices.size(),
      usage
    )
  );
  return Geometry {
    std::move(vertex_buffer),
    std::move(index_buffer),
    static_cast<uint32_t>(parsed.indices.size()),
  };
}

} // namespace hierro
