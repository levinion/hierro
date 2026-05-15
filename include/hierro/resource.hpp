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
#include <vk_mem_alloc.h>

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

class Renderer;

struct Allocator {
  VmaAllocator allocator = nullptr;
  static absl::StatusOr<std::shared_ptr<Allocator>> init(Renderer* renderer);

  ~Allocator() {
    vmaDestroyAllocator(this->allocator);
  };
};

struct Buffer {
  std::shared_ptr<Allocator> allocator;
  vk::Buffer buffer = nullptr;
  VmaAllocation allocation = nullptr;
  VmaAllocationInfo* alloc_info = nullptr;

  static absl::StatusOr<std::unique_ptr<Buffer>> init(
    std::shared_ptr<Allocator> allocator,
    const VkBufferCreateInfo* buffer_info
  ) {
    auto buffer = std::make_unique<Buffer>();
    buffer->allocator = allocator;
    buffer->alloc_info = new VmaAllocationInfo();

    auto alloc_info = VmaAllocationCreateInfo();
    alloc_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
      | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT
      | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO;

    auto vk_buffer = VkBuffer();

    auto result = vmaCreateBuffer(
      allocator->allocator,
      buffer_info,
      &alloc_info,
      &vk_buffer,
      &buffer->allocation,
      buffer->alloc_info
    );

    if (result != VK_SUCCESS) {
      return absl::InternalError("failed to alloc buffer");
    }

    buffer->buffer = vk::Buffer(vk_buffer);

    return buffer;
  }

  void write(const void* data, size_t size) {
    memcpy(this->alloc_info->pMappedData, data, size);
  }

  ~Buffer() {
    if (this->buffer)
      vmaDestroyBuffer(
        this->allocator->allocator,
        this->buffer,
        this->allocation
      );
    if (this->alloc_info)
      delete this->alloc_info;
  }
};

struct Image {
  vk::Image image = nullptr;
  std::shared_ptr<Allocator> allocator = nullptr;
  VmaAllocation allocation = nullptr;
  VmaAllocationInfo* alloc_info = nullptr;

  static absl::StatusOr<std::unique_ptr<Image>> init(
    std::shared_ptr<Allocator> allocator,
    const VkImageCreateInfo* image_info
  ) {
    auto image = std::make_unique<Image>();
    image->allocator = allocator;

    auto alloc_info = VmaAllocationCreateInfo();
    alloc_info.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO;

    VkImage vk_image;

    auto result = vmaCreateImage(
      allocator->allocator,
      image_info,
      &alloc_info,
      &vk_image,
      &image->allocation,
      image->alloc_info
    );

    if (result != VK_SUCCESS) {
      return absl::InternalError("failed to alloc image");
    }

    image->image = vk::Image(vk_image);

    return image;
  }

  ~Image() {
    if (this->image)
      vmaDestroyImage(
        this->allocator->allocator,
        this->image,
        this->allocation
      );
    if (this->alloc_info)
      delete this->alloc_info;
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
