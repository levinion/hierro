#pragma once

#include <absl/status/status.h>
#include <absl/status/statusor.h>
#include <absl/status/status_macros.h>
#include <absl/status/vk_status_macros.h>
#include <vulkan/vulkan_raii.hpp>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <stb/stb_image.h>
#include <tiny_obj_loader.h>
#include <absl/container/flat_hash_map.h>
#include <tiny_obj_loader.h>
#include <glm/gtx/hash.hpp>

namespace hierro {

struct Vertex {
  glm::vec3 pos;
  glm::vec3 color;
  glm::vec2 tex_coord;

  static vk::VertexInputBindingDescription get_binding_description() {
    return vk::VertexInputBindingDescription()
      .setBinding(0)
      .setStride(sizeof(Vertex))
      .setInputRate(vk::VertexInputRate::eVertex);
  }

  static std::array<vk::VertexInputAttributeDescription, 3>
  get_attribute_descriptions() {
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

  bool operator==(const Vertex& other) const {
    return pos == other.pos && color == other.color
      && tex_coord == other.tex_coord;
  }
};

struct Buffer {
  vk::raii::Buffer buffer = VK_NULL_HANDLE;
  vk::raii::DeviceMemory memory = VK_NULL_HANDLE;
  void* data = nullptr;
  bool mapped = false;

  absl::Status map(size_t size) {
    VK_ASSIGN_OR_RETURN(this->data, this->memory.mapMemory(0, size));
    return absl::OkStatus();
  }

  void write(const void* data, size_t size) {
    memcpy(this->data, data, size);
  }

  void unmap() {
    this->memory.unmapMemory();
  }

  void reset() {
    this->buffer = nullptr;
    this->memory = nullptr;
    this->mapped = false;
    this->data = nullptr;
  }
};

struct Image {
  vk::raii::Image image = VK_NULL_HANDLE;
  vk::raii::DeviceMemory memory = VK_NULL_HANDLE;
  void* data = nullptr;
  bool mapped = false;

  absl::Status map(size_t size) {
    VK_ASSIGN_OR_RETURN(this->data, this->memory.mapMemory(0, size));
    return absl::OkStatus();
  }

  void write(const void* data, size_t size) {
    memcpy(this->data, data, size);
  }

  void unmap() {
    this->memory.unmapMemory();
  }

  void reset() {
    this->image = nullptr;
    this->memory = nullptr;
    this->mapped = false;
    this->data = nullptr;
  }
};

struct Model {
  tinyobj::attrib_t attrib;
  std::vector<tinyobj::shape_t> shapes;
  std::vector<tinyobj::material_t> materials;

  absl::Status load(std::string path) {
    std::string warn, err;
    if (!tinyobj::LoadObj(
          &attrib,
          &shapes,
          &materials,
          &warn,
          &err,
          path.c_str()
        )) {
      return absl::InternalError(warn + err);
    }
    return absl::OkStatus();
  }
};

struct UniformBufferObject {
  alignas(16) glm::mat4 model;
  alignas(16) glm::mat4 view;
  alignas(16) glm::mat4 proj;
};
} // namespace hierro

namespace std {
template<>
struct hash<hierro::Vertex> {
  size_t operator()(hierro::Vertex const& vertex) const {
    return ((hash<glm::vec3>()(vertex.pos)
             ^ (hash<glm::vec3>()(vertex.color) << 1))
            >> 1)
      ^ (hash<glm::vec2>()(vertex.tex_coord) << 1);
  }
};
} // namespace std
