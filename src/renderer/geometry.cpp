#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <cstdint>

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
  // True device-local destination: no host mapping, copied via staging.
  ASSIGN_OR_RETURN(
    auto device_buffer,
    Buffer::init_device_local(
      *this,
      vk::BufferCreateInfo().setSize(size).setUsage(usage | vk::BufferUsageFlagBits::eTransferDst)
    )
  );
  RETURN_IF_ERROR(this->copy_buffer(staging->buffer, device_buffer->buffer, size));
  return device_buffer;
}

hierro::StatusOr<std::unique_ptr<Buffer>>
Renderer::create_vertex_buffer(std::vector<Vertex> vertices) {
  if (vertices.empty()) {
    return hierro::InvalidArgument("create_vertex_buffer: empty vertices");
  }
  return this->create_device_buffer(
    vertices.data(),
    sizeof(vertices[0]) * vertices.size(),
    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
  );
}

hierro::Status
Renderer::copy_buffer(vk::Buffer src_buffer, vk::Buffer dst_buffer, vk::DeviceSize size) {
  ASSIGN_OR_RETURN(auto command_copy_buffer, this->begin_single_time_commands());

  command_copy_buffer.copyBuffer(
    src_buffer,
    dst_buffer,
    vk::BufferCopy().setSrcOffset(0).setDstOffset(0).setSize(size)
  );

  RETURN_IF_ERROR(this->end_single_time_commands(std::move(command_copy_buffer)));

  return hierro::Ok();
}

hierro::StatusOr<std::unique_ptr<Buffer>>
Renderer::create_index_buffer(std::vector<uint32_t> indices) {
  if (indices.empty()) {
    return hierro::InvalidArgument("create_index_buffer: empty indices");
  }
  return this->create_device_buffer(
    indices.data(),
    sizeof(uint32_t) * indices.size(),
    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
  );
}

hierro::StatusOr<Geometry> Renderer::create_geometry(MeshData parsed) {
  uint32_t index_count = parsed.indices.size();
  ASSIGN_OR_RETURN(auto vb, this->create_vertex_buffer(std::move(parsed.vertices)));
  ASSIGN_OR_RETURN(auto ib, this->create_index_buffer(std::move(parsed.indices)));
  Geometry g;
  g.vertex_buffer = std::move(vb);
  g.index_buffer = std::move(ib);
  g.index_count = index_count;
  return g;
}

} // namespace hierro
