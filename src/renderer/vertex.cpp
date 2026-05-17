#include "hierro/renderer/vertex.hpp"

namespace hierro {

vk::VertexInputBindingDescription Vertex::get_binding_description() {
  return vk::VertexInputBindingDescription()
    .setBinding(0)
    .setStride(sizeof(Vertex))
    .setInputRate(vk::VertexInputRate::eVertex);
}

std::array<vk::VertexInputAttributeDescription, 3>
Vertex::get_attribute_descriptions() {
  return std::array {
    vk::VertexInputAttributeDescription()
      .setLocation(0)
      .setBinding(0)
      .setFormat(vk::Format::eR32G32B32Sfloat)
      .setOffset(offsetof(Vertex, pos)),
    vk::VertexInputAttributeDescription()
      .setLocation(1)
      .setBinding(0)
      .setFormat(vk::Format::eR32G32B32Sfloat)
      .setOffset(offsetof(Vertex, color)),
    vk::VertexInputAttributeDescription()
      .setLocation(2)
      .setBinding(0)
      .setFormat(vk::Format::eR32G32Sfloat)
      .setOffset(offsetof(Vertex, tex_coord)),
  };
};

} // namespace hierro
