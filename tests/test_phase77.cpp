#include "check.hpp"
#include "hierro/hierro.hpp"
#include "hierro/native/vulkan.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>

namespace {

struct SamplePush {
  uint32_t src_image = UINT32_MAX;
  uint32_t src_sampler = UINT32_MAX;
};

uint32_t find_memory_type(
  vk::PhysicalDevice physical,
  uint32_t type_bits,
  vk::MemoryPropertyFlags required
) {
  const auto properties = physical.getMemoryProperties();
  for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
    if (
      (type_bits & (1u << i)) != 0u
      && (properties.memoryTypes[i].propertyFlags & required) == required
    ) {
      return i;
    }
  }
  return UINT32_MAX;
}

struct ExternalImage {
  vk::Device device {};
  vk::Image image {};
  vk::DeviceMemory memory {};
  vk::ImageView view {};

  ~ExternalImage() {
    if (!this->device) {
      return;
    }
    if (this->view) {
      this->device.destroyImageView(this->view);
    }
    if (this->image) {
      this->device.destroyImage(this->image);
    }
    if (this->memory) {
      this->device.freeMemory(this->memory);
    }
  }
};

struct ExternalBuffer {
  vk::Device device {};
  vk::Buffer buffer {};
  vk::DeviceMemory memory {};
  vk::DeviceSize size = 0;

  ~ExternalBuffer() {
    if (!this->device) {
      return;
    }
    if (this->buffer) {
      this->device.destroyBuffer(this->buffer);
    }
    if (this->memory) {
      this->device.freeMemory(this->memory);
    }
  }
};

hierro::Status init_external_image(
  vk::PhysicalDevice physical,
  vk::Device device,
  vk::Format format,
  uint32_t width,
  uint32_t height,
  vk::ImageUsageFlags usage,
  ExternalImage& out
) {
  out.device = device;
  out.image = device
                .createImage(
                  vk::ImageCreateInfo()
                    .setImageType(vk::ImageType::e2D)
                    .setFormat(format)
                    .setExtent({ width, height, 1 })
                    .setMipLevels(1)
                    .setArrayLayers(1)
                    .setSamples(vk::SampleCountFlagBits::e1)
                    .setTiling(vk::ImageTiling::eOptimal)
                    .setUsage(usage)
                    .setSharingMode(vk::SharingMode::eExclusive)
                    .setInitialLayout(vk::ImageLayout::eUndefined)
                )
                .value;
  const auto requirements = device.getImageMemoryRequirements(out.image);
  const auto memory_type = find_memory_type(
    physical,
    requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eDeviceLocal
  );
  if (memory_type == UINT32_MAX) {
    return hierro::Unsupported("no device-local memory type for external image");
  }
  out.memory = device
                 .allocateMemory(
                   vk::MemoryAllocateInfo()
                     .setAllocationSize(requirements.size)
                     .setMemoryTypeIndex(memory_type)
                 )
                 .value;
  if (device.bindImageMemory(out.image, out.memory, 0) != vk::Result::eSuccess) {
    return hierro::DeviceError("failed to bind external image memory");
  }
  out.view = device
               .createImageView(
                 vk::ImageViewCreateInfo()
                   .setImage(out.image)
                   .setViewType(vk::ImageViewType::e2D)
                   .setFormat(format)
                   .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 })
               )
               .value;
  return hierro::Ok();
}

hierro::Status init_external_buffer(
  vk::PhysicalDevice physical,
  vk::Device device,
  vk::DeviceSize size,
  vk::BufferUsageFlags usage,
  ExternalBuffer& out
) {
  out.device = device;
  out.size = size;
  out.buffer = device
                 .createBuffer(
                   vk::BufferCreateInfo()
                     .setSize(size)
                     .setUsage(usage)
                     .setSharingMode(vk::SharingMode::eExclusive)
                 )
                 .value;
  const auto requirements = device.getBufferMemoryRequirements(out.buffer);
  const auto memory_type = find_memory_type(
    physical,
    requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
  );
  if (memory_type == UINT32_MAX) {
    return hierro::Unsupported("no host-visible memory type for external readback");
  }
  out.memory = device
                 .allocateMemory(
                   vk::MemoryAllocateInfo()
                     .setAllocationSize(requirements.size)
                     .setMemoryTypeIndex(memory_type)
                 )
                 .value;
  if (device.bindBufferMemory(out.buffer, out.memory, 0) != vk::Result::eSuccess) {
    return hierro::DeviceError("failed to bind external buffer memory");
  }
  return hierro::Ok();
}

// Transitions and clears an externally owned image into `new_layout`, leaving
// it there.
hierro::Status seed_external_image(
  hierro::Renderer& renderer,
  vk::Image image,
  vk::ImageLayout old_layout,
  vk::ImageLayout new_layout,
  vk::AccessFlags2 src_access,
  const vk::ImageSubresourceRange& range,
  const std::array<float, 4>& clear_color
) {
  const bool from_undefined = old_layout == vk::ImageLayout::eUndefined;
  const vk::PipelineStageFlags2 src_stage = from_undefined
    ? vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eTopOfPipe)
    : vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands);
  const auto barrier = vk::ImageMemoryBarrier2()
                         .setSrcStageMask(src_stage)
                         .setSrcAccessMask(from_undefined ? vk::AccessFlags2 {} : src_access)
                         .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                         .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
                         .setOldLayout(old_layout)
                         .setNewLayout(new_layout)
                         .setImage(image)
                         .setSubresourceRange(range);
  const std::array<vk::ImageSubresourceRange, 1> ranges { range };
  return hierro::native::vulkan::immediate_submit(
    renderer,
    [&](vk::CommandBuffer command_buffer) -> hierro::Status {
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barrier));
      command_buffer.clearColorImage(
        image,
        new_layout,
        vk::ClearColorValue(clear_color),
        ranges
      );
      return hierro::Ok();
    }
  );
}

hierro::Status run_packed_region_update() {
  constexpr uint32_t W = 8;
  constexpr uint32_t H = 8;
  const std::array<uint8_t, 4> background { 12, 34, 56, 255 };

  ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ W, H }, hierro::Format::eB8G8R8A8Unorm)
  );
  std::vector<uint8_t> pixels(size_t(W) * H * 4);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      const size_t index = (size_t(y) * W + x) * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        pixels[index + channel] = background[channel];
      }
    }
  }
  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() };
  ASSIGN_OR_RETURN(auto texture, hierro::Texture::create(*renderer, desc));
  ASSIGN_OR_RETURN(
    auto handle,
    renderer->resources().add_texture("packed", std::move(texture))
  );

  // Region A: tightly packed (row_stride == 0), 3x3 at (1, 2), each row a
  // distinct color so a row-packing mistake shows up.
  const std::array<std::array<uint8_t, 4>, 3> region_a_colors {{
    { 200, 10, 10, 255 },
    { 10, 200, 10, 255 },
    { 10, 10, 200, 255 },
  }};
  std::vector<uint8_t> region_a(size_t(3) * 3 * 4);
  for (uint32_t row = 0; row < 3; ++row) {
    for (uint32_t col = 0; col < 3; ++col) {
      const size_t index = (size_t(row) * 3 + col) * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        region_a[index + channel] = region_a_colors[row][channel];
      }
    }
  }
  // Region B: explicit row_stride == width * texel_bytes, 2x2 at (5, 4).
  const std::array<uint8_t, 4> region_b_color { 0, 180, 180, 255 };
  std::vector<uint8_t> region_b(size_t(2) * 8);
  for (uint32_t row = 0; row < 2; ++row) {
    for (uint32_t col = 0; col < 2; ++col) {
      const size_t index = size_t(row) * 8 + col * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        region_b[index + channel] = region_b_color[channel];
      }
    }
  }

  const std::array<hierro::TextureRegionUpload, 2> regions {{
    hierro::TextureRegionUpload {
      .x = 1,
      .y = 2,
      .width = 3,
      .height = 3,
      .row_stride = 0,
      .pixels = region_a,
    },
    hierro::TextureRegionUpload {
      .x = 5,
      .y = 4,
      .width = 2,
      .height = 2,
      .row_stride = 8,
      .pixels = region_b,
    },
  }};
  RETURN_IF_ERROR(renderer->resources().update_texture_regions(handle, regions));

  ASSIGN_OR_RETURN(auto imported, renderer->graph().add_texture("packed", handle));
  const auto target =
    renderer->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  bool callback_ran = false;
  hierro::Format captured_format = hierro::Format::eUndefined;
  hierro::Rect2D captured_area {};
  auto& pass = renderer->graph().add_pass("sample_packed").read(imported).write(target);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/sample_to_target.spv"));
  pass.on_execute(
    [imported, &callback_ran, &captured_format, &captured_area](
      hierro::RenderContext& ctx
    ) -> hierro::Status {
      ASSIGN_OR_RETURN(auto sampled, ctx.sampled(imported));
      ctx.push_data(SamplePush { sampled.image, sampled.sampler });
      callback_ran = true;
      captured_format = ctx.target_format();
      captured_area = ctx.render_area();
      ctx.draw(3);
      return hierro::Ok();
    }
  );

  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto readback, renderer->readback<uint8_t>(target));
  bool matches = readback.size() == size_t(W) * H * 4;
  for (uint32_t y = 0; y < H && matches; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      std::array<uint8_t, 4> expected = background;
      if (x >= 1 && x < 4 && y >= 2 && y < 5) {
        expected = region_a_colors[y - 2];
      } else if (x >= 5 && x < 7 && y >= 4 && y < 6) {
        expected = region_b_color;
      }
      const size_t index = (size_t(y) * W + x) * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        if (readback[index + channel] != expected[channel]) {
          matches = false;
        }
      }
    }
  }
  test::check(
    matches,
    "tightly packed and equal-stride region uploads write every row correctly"
  );
  test::check(
    callback_ran && captured_format == hierro::Format::eR8G8B8A8Unorm,
    "RenderContext::target_format reports the pass primary color attachment format"
  );
  test::check(
    captured_area == hierro::Rect2D { 0, 0, W, H },
    "RenderContext::render_area defaults to the full pass extent"
  );
  return hierro::Ok();
}

hierro::Status run_external_interop() {
  constexpr uint32_t W = 4;
  constexpr uint32_t H = 4;
  constexpr uint64_t kTimeoutNs = 5'000'000'000ULL;
  const std::array<uint8_t, 4> yellow_bgra { 0, 255, 255, 255 };
  const std::array<uint8_t, 4> magenta_bgra { 255, 0, 255, 255 };

  hierro::native::vulkan::NativeHeadlessDesc renderer_desc;
  renderer_desc.extent = { W, H };
  renderer_desc.format = hierro::Format::eB8G8R8A8Unorm;
  ASSIGN_OR_RETURN(auto renderer, hierro::native::vulkan::init_headless(renderer_desc));
  const auto physical = hierro::native::vulkan::physical_device(*renderer);
  const auto device = hierro::native::vulkan::device(*renderer);

  ExternalImage external_texture;
  RETURN_IF_ERROR(init_external_image(
    physical,
    device,
    vk::Format::eB8G8R8A8Unorm,
    W,
    H,
    vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc
      | vk::ImageUsageFlagBits::eTransferDst,
    external_texture
  ));
  ExternalImage external_target;
  RETURN_IF_ERROR(init_external_image(
    physical,
    device,
    vk::Format::eB8G8R8A8Unorm,
    W,
    H,
    vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc
      | vk::ImageUsageFlagBits::eTransferDst,
    external_target
  ));
  ExternalBuffer readback;
  RETURN_IF_ERROR(init_external_buffer(
    physical,
    device,
    vk::DeviceSize(W) * H * 4,
    vk::BufferUsageFlagBits::eTransferDst,
    readback
  ));

  const vk::ImageSubresourceRange color_range {
    vk::ImageAspectFlagBits::eColor,
    0,
    1,
    0,
    1,
  };
  // Seed the external texture yellow and the render target magenta, both
  // starting in eGeneral to exercise automatic layout transitions.
  RETURN_IF_ERROR(seed_external_image(
    *renderer,
    external_texture.image,
    vk::ImageLayout::eUndefined,
    vk::ImageLayout::eGeneral,
    {},
    color_range,
    { 1.f, 1.f, 0.f, 1.f }
  ));
  RETURN_IF_ERROR(seed_external_image(
    *renderer,
    external_target.image,
    vk::ImageLayout::eUndefined,
    vk::ImageLayout::eGeneral,
    {},
    color_range,
    { 1.f, 0.f, 1.f, 1.f }
  ));

  auto& resources = renderer->resources();
  hierro::native::vulkan::ExternalImageViewDesc image_desc;
  image_desc.image = external_texture.image;
  image_desc.image_view = external_texture.view;
  image_desc.format = vk::Format::eB8G8R8A8Unorm;
  image_desc.extent = { W, H };
  image_desc.current_layout = vk::ImageLayout::eGeneral;
  ASSIGN_OR_RETURN(
    auto tex_handle,
    hierro::native::vulkan::import_external_image(*renderer, resources, "external_tex", image_desc)
  );

  auto& graph = renderer->graph();
  ASSIGN_OR_RETURN(auto imported, graph.add_texture("external_tex", tex_handle));

  struct Introspection {
    bool called = false;
    hierro::Format format = hierro::Format::eUndefined;
    hierro::Rect2D area {};
  };
  Introspection introspection;
  auto& pass = graph.add_pass("external_sample");
  pass.write_color(
    hierro::ColorAttachment { hierro::SWAPCHAIN_ID, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
  );
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/sample_to_target.spv"));
  pass.on_execute(
    [imported, &introspection](hierro::RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto sampled, ctx.sampled(imported));
      ctx.push_data(SamplePush { sampled.image, sampled.sampler });
      introspection.called = true;
      introspection.format = ctx.target_format();
      introspection.area = ctx.render_area();
      ctx.draw(3);
      return hierro::Ok();
    }
  );

  hierro::native::vulkan::ExternalRenderTargetDesc target;
  target.image = external_target.image;
  target.image_view = external_target.view;
  target.format = vk::Format::eB8G8R8A8Unorm;
  target.extent = { W, H };
  target.initial_layout = vk::ImageLayout::eGeneral;
  target.final_layout = vk::ImageLayout::eTransferSrcOptimal;

  uint32_t post_render_calls = 0;
  const auto attach_post_render = [&](hierro::native::vulkan::ExternalSyncDesc& sync) {
    sync.post_render = [&](vk::CommandBuffer command_buffer) -> hierro::Status {
      ++post_render_calls;
      const std::array<vk::ImageMemoryBarrier2, 1> to_transfer {
        vk::ImageMemoryBarrier2()
          .setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
          .setSrcAccessMask(
            vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eTransferRead
          )
          .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
          .setDstAccessMask(vk::AccessFlagBits2::eTransferRead)
          .setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
          .setNewLayout(vk::ImageLayout::eTransferSrcOptimal)
          .setImage(external_target.image)
          .setSubresourceRange(color_range),
      };
      command_buffer.pipelineBarrier2(
        vk::DependencyInfo().setImageMemoryBarriers(to_transfer)
      );
      command_buffer.copyImageToBuffer(
        external_target.image,
        vk::ImageLayout::eTransferSrcOptimal,
        readback.buffer,
        vk::BufferImageCopy()
          .setBufferOffset(0)
          .setBufferRowLength(0)
          .setBufferImageHeight(0)
          .setImageSubresource({ vk::ImageAspectFlagBits::eColor, 0, 0, 1 })
          .setImageOffset({ 0, 0, 0 })
          .setImageExtent({ W, H, 1 })
      );
      const std::array<vk::MemoryBarrier2, 1> to_host {
        vk::MemoryBarrier2()
          .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
          .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
          .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
          .setDstAccessMask(vk::AccessFlagBits2::eHostRead),
      };
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setMemoryBarriers(to_host));
      return hierro::Ok();
    };
  };

  const auto read_pixels = [&]() -> std::vector<uint8_t> {
    std::vector<uint8_t> out(size_t(W) * H * 4, 0);
    auto* mapped =
      static_cast<const uint8_t*>(device.mapMemory(readback.memory, 0, readback.size).value);
    if (mapped != nullptr) {
      std::memcpy(out.data(), mapped, out.size());
    }
    device.unmapMemory(readback.memory);
    return out;
  };
  const auto pixel_at = [](const std::vector<uint8_t>& pixels, uint32_t x, uint32_t y) {
    const size_t offset = (size_t(y) * W + x) * 4;
    return std::array<uint8_t, 4> {
      pixels[offset],
      pixels[offset + 1],
      pixels[offset + 2],
      pixels[offset + 3],
    };
  };
  const auto all_pixels_equal =
    [&](const std::vector<uint8_t>& pixels, const std::array<uint8_t, 4>& expected) {
      bool same = pixels.size() == size_t(W) * H * 4;
      for (uint32_t y = 0; y < H && same; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
          same = same && pixel_at(pixels, x, y) == expected;
        }
      }
      return same;
    };

  // Frame 1: full-extent external render sampling the imported texture
  // (tracked layout eGeneral -> automatically transitioned to shader-read).
  hierro::native::vulkan::ExternalSyncDesc sync;
  sync.external_read_textures =
    std::span<const hierro::TextureHandle>(&tex_handle, 1);
  attach_post_render(sync);
  uint64_t serial = 0;
  sync.out_submit_serial = &serial;
  bool deferred_ran = false;
  introspection = {};
  RETURN_IF_ERROR(hierro::native::vulkan::render_frame_to_external(*renderer, target, sync));
  test::check(serial > 0, "out_submit_serial receives the assigned timeline serial");
  renderer->defer_release(serial, [&]() { deferred_ran = true; });
  RETURN_IF_ERROR(renderer->wait_serial(serial, kTimeoutNs));
  test::check(deferred_ran, "out_submit_serial works with defer_release + wait_serial");
  test::check(post_render_calls == 1, "post_render runs for the external frame");
  test::check(
    introspection.called && introspection.format == hierro::Format::eB8G8R8A8Unorm,
    "external RenderContext::target_format reports the external target format"
  );
  test::check(
    introspection.area == hierro::Rect2D { 0, 0, W, H },
    "RenderContext::render_area is the full extent without a sub-rect"
  );
  test::check(
    all_pixels_equal(read_pixels(), yellow_bgra),
    "external image transitioned from eGeneral is sampled into the target"
  );

  // Frame 2: sub-rect render_area. Re-seed the target magenta (keeping it in
  // eGeneral) and load instead of clear so outside pixels stay untouched.
  RETURN_IF_ERROR(seed_external_image(
    *renderer,
    external_target.image,
    vk::ImageLayout::eTransferSrcOptimal,
    vk::ImageLayout::eGeneral,
    vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eColorAttachmentWrite
      | vk::AccessFlagBits2::eMemoryWrite,
    color_range,
    { 1.f, 0.f, 1.f, 1.f }
  ));
  target.initial_layout = vk::ImageLayout::eGeneral;
  target.render_area = vk::Rect2D { { 1, 1 }, { 2, 2 } };
  pass.write_color(
    hierro::ColorAttachment { hierro::SWAPCHAIN_ID, hierro::LoadOp::eLoad, { 0.f, 0.f, 0.f, 0.f } }
  );
  hierro::native::vulkan::ExternalSyncDesc subrect_sync;
  subrect_sync.external_read_textures =
    std::span<const hierro::TextureHandle>(&tex_handle, 1);
  attach_post_render(subrect_sync);
  uint64_t subrect_serial = 0;
  subrect_sync.out_submit_serial = &subrect_serial;
  introspection = {};
  RETURN_IF_ERROR(
    hierro::native::vulkan::render_frame_to_external(*renderer, target, subrect_sync)
  );
  RETURN_IF_ERROR(renderer->wait_serial(subrect_serial, kTimeoutNs));
  test::check(
    introspection.called && introspection.area == hierro::Rect2D { 1, 1, 2, 2 },
    "RenderContext::render_area reports the external sub-rect"
  );
  test::check(
    introspection.format == hierro::Format::eB8G8R8A8Unorm,
    "RenderContext::target_format stays the external target format under a sub-rect"
  );
  {
    const auto pixels = read_pixels();
    bool inside = true;
    bool outside = true;
    for (uint32_t y = 0; y < H; ++y) {
      for (uint32_t x = 0; x < W; ++x) {
        const bool in_area = x >= 1 && x < 3 && y >= 1 && y < 3;
        if (in_area) {
          inside = inside && pixel_at(pixels, x, y) == yellow_bgra;
        } else {
          outside = outside && pixel_at(pixels, x, y) == magenta_bgra;
        }
      }
    }
    test::check(inside, "sub-rect external render samples the transitioned texture");
    test::check(outside, "sub-rect external render preserves pixels outside render_area");
  }

  // Frame 3: host re-marks the external texture layout via
  // set_external_image_layout after transitioning it to eGeneral; hierro must
  // emit the transition again and sample it correctly.
  RETURN_IF_ERROR(seed_external_image(
    *renderer,
    external_texture.image,
    vk::ImageLayout::eShaderReadOnlyOptimal,
    vk::ImageLayout::eGeneral,
    vk::AccessFlagBits2::eShaderRead,
    color_range,
    { 1.f, 1.f, 0.f, 1.f }
  ));
  RETURN_IF_ERROR(
    hierro::native::vulkan::set_external_image_layout(
      resources,
      tex_handle,
      vk::ImageLayout::eGeneral
    )
  );
  target.initial_layout = vk::ImageLayout::eTransferSrcOptimal;
  target.render_area.reset();
  pass.write_color(
    hierro::ColorAttachment { hierro::SWAPCHAIN_ID, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } }
  );
  hierro::native::vulkan::ExternalSyncDesc remark_sync;
  remark_sync.external_read_textures =
    std::span<const hierro::TextureHandle>(&tex_handle, 1);
  attach_post_render(remark_sync);
  uint64_t remark_serial = 0;
  remark_sync.out_submit_serial = &remark_serial;
  introspection = {};
  RETURN_IF_ERROR(
    hierro::native::vulkan::render_frame_to_external(*renderer, target, remark_sync)
  );
  RETURN_IF_ERROR(renderer->wait_serial(remark_serial, kTimeoutNs));
  test::check(
    introspection.area == hierro::Rect2D { 0, 0, W, H },
    "clearing render_area restores the full-extent render_area"
  );
  test::check(
    all_pixels_equal(read_pixels(), yellow_bgra),
    "set_external_image_layout re-arms automatic transition and sampling"
  );
  test::check(post_render_calls == 3, "post_render runs once per submitted external frame");

  const auto missing_layout = hierro::native::vulkan::set_external_image_layout(
    resources,
    hierro::TextureHandle {},
    vk::ImageLayout::eGeneral
  );
  test::check(
    !missing_layout && missing_layout.error().code == hierro::Code::NotFound,
    "set_external_image_layout rejects an invalid handle"
  );

  // post_render errors abort cleanly without submitting or writing the serial.
  hierro::native::vulkan::ExternalSyncDesc failing_sync;
  failing_sync.wait_idle = true;
  failing_sync.post_render = [](vk::CommandBuffer) -> hierro::Status {
    return hierro::Internal("intentional post_render failure");
  };
  uint64_t failure_serial = 777;
  failing_sync.out_submit_serial = &failure_serial;
  const auto failure =
    hierro::native::vulkan::render_frame_to_external(*renderer, target, failing_sync);
  test::check(
    !failure && failure.error().code == hierro::Code::Internal,
    "post_render errors propagate"
  );
  test::check(
    failure_serial == 777 && post_render_calls == 3,
    "failed post_render does not submit or write out_submit_serial"
  );

  // The renderer stays usable after an aborted frame.
  hierro::native::vulkan::ExternalSyncDesc recovery_sync;
  recovery_sync.wait_idle = true;
  recovery_sync.external_read_textures =
    std::span<const hierro::TextureHandle>(&tex_handle, 1);
  attach_post_render(recovery_sync);
  uint64_t recovery_serial = 0;
  recovery_sync.out_submit_serial = &recovery_serial;
  RETURN_IF_ERROR(
    hierro::native::vulkan::render_frame_to_external(*renderer, target, recovery_sync)
  );
  test::check(recovery_serial > remark_serial, "external renderer recovers after post_render failure");
  test::check(
    all_pixels_equal(read_pixels(), yellow_bgra),
    "recovered external frame still samples the external texture"
  );
  return hierro::Ok();
}

hierro::Status run_render_plugin_external_driver() {
  ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ 8, 8 }, hierro::Format::eR8G8B8A8Unorm)
  );
  auto* renderer_ptr = renderer.get();
  hierro::App app;
  app.insert_resource<hierro::RenderDevice>(
    hierro::RenderDevice { std::move(renderer) }
  );
  hierro::RenderConfig config;
  config.width = 8;
  config.height = 8;
  config.headless_format = hierro::Format::eR8G8B8A8Unorm;
  config.external_frame_driver = true;
  app.add_plugin<hierro::RenderPlugin>(config);
  RETURN_IF_ERROR(app.finish());

  auto* render_device = app.world().try_resource<hierro::RenderDevice>();
  test::check(
    render_device != nullptr && render_device->renderer.get() == renderer_ptr,
    "RenderPlugin adopts a pre-inserted RenderDevice"
  );
  test::check(
    app.world().has_resource<hierro::Assets<hierro::TextureAsset>>()
      && app.world().has_resource<hierro::Assets<hierro::MeshAsset>>(),
    "RenderPlugin ensures texture and mesh asset storages in host mode"
  );

  RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Render, app.world()));
  test::check(
    renderer_ptr->last_submitted_serial() == 0,
    "external_frame_driver does not auto-submit in Stage::Render"
  );
  RETURN_IF_ERROR(app.update());
  test::check(
    renderer_ptr->last_submitted_serial() == 0,
    "external_frame_driver does not auto-submit during App::update"
  );
  RETURN_IF_ERROR(renderer_ptr->render_frame());
  test::check(
    renderer_ptr->last_submitted_serial() > 0,
    "adopted renderer remains usable for host-driven frames"
  );
  return hierro::Ok();
}

hierro::Status run_render_plugin_auto_driver() {
  ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ 8, 8 }, hierro::Format::eR8G8B8A8Unorm)
  );
  auto* renderer_ptr = renderer.get();
  hierro::App app;
  app.insert_resource<hierro::RenderDevice>(
    hierro::RenderDevice { std::move(renderer) }
  );
  hierro::RenderConfig config;
  config.width = 8;
  config.height = 8;
  config.headless_format = hierro::Format::eR8G8B8A8Unorm;
  app.add_plugin<hierro::RenderPlugin>(config);
  RETURN_IF_ERROR(app.finish());

  auto* render_device = app.world().try_resource<hierro::RenderDevice>();
  test::check(
    render_device != nullptr && render_device->renderer.get() == renderer_ptr,
    "default RenderPlugin adopts a pre-inserted RenderDevice"
  );
  RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Render, app.world()));
  test::check(
    renderer_ptr->last_submitted_serial() > 0,
    "default RenderPlugin still auto-submits in Stage::Render"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_packed_region_update());
  EXIT_IF_ERROR(run_external_interop());
  EXIT_IF_ERROR(run_render_plugin_external_driver());
  EXIT_IF_ERROR(run_render_plugin_auto_driver());
  return test::report();
}
