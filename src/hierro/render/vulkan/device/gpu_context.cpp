#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include <string>

namespace hierro {
namespace {
#if HIERRO_ENABLE_VALIDATION
  void log_device_fault(vk::raii::Device& device) {
    auto proc =
      (PFN_vkGetDeviceFaultInfoEXT)vkGetDeviceProcAddr(*device, "vkGetDeviceFaultInfoEXT");
    if (!proc) {
      hierro::log::error("render", "[FAULT] vkGetDeviceFaultInfoEXT proc NOT available");
      return;
    }
    VkDeviceFaultCountsEXT counts {};
    counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
    VkResult fr = proc(*device, &counts, nullptr);
    hierro::log::error(
      "render",
      "[FAULT] device lost, query={}, addr={}, vendor={}, bin={}",
      (int)fr,
      counts.addressInfoCount,
      counts.vendorInfoCount,
      (size_t)counts.vendorBinarySize
    );
    if (fr != VK_SUCCESS) {
      return;
    }
    std::vector<VkDeviceFaultAddressInfoEXT> addr_infos(counts.addressInfoCount);
    std::vector<VkDeviceFaultVendorInfoEXT> vendor_infos(counts.vendorInfoCount);
    std::vector<uint8_t> vendor_bin(counts.vendorBinarySize);
    VkDeviceFaultInfoEXT info {};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
    info.pAddressInfos = addr_infos.data();
    info.pVendorInfos = vendor_infos.data();
    info.pVendorBinaryData = vendor_bin.data();
    VkResult fr2 = proc(*device, &counts, &info);
    hierro::log::error(
      "render",
      "[FAULT] detail={}, desc={}",
      (int)fr2,
      info.description[0] ? info.description : "<null>"
    );
    for (auto& a : addr_infos) {
      hierro::log::error(
        "render",
        "[FAULT] addr type={}, addr=0x{:x}, prec={}",
        (int)a.addressType,
        (uint64_t)a.reportedAddress,
        (size_t)a.addressPrecision
      );
    }
    for (auto& v : vendor_infos) {
      hierro::log::error(
        "render",
        "[FAULT] vendor desc={}, code={}, data=0x{:x}",
        v.description[0] ? v.description : "<null>",
        v.vendorFaultCode,
        (uint64_t)v.vendorFaultData
      );
    }
  }
#else
  void log_device_fault(vk::raii::Device&) {}
#endif
} // namespace

hierro::StatusOr<std::unique_ptr<GpuContext>>
GpuContext::init(std::shared_ptr<SurfaceProvider> provider) {
  auto gpu = std::make_unique<GpuContext>();
  gpu->surface_provider = std::move(provider);
  HIERRO_ASSIGN_OR_RETURN(gpu->instance, Instance::init(gpu->surface_provider.get()));
  if (gpu->surface_provider && gpu->surface_provider->needs_physical_device_for_surface()) {
    HIERRO_ASSIGN_OR_RETURN(
      gpu->device,
      Device::init_with_surface_provider(*gpu->instance, *gpu->surface_provider)
    );
    gpu->surface = vk::raii::SurfaceKHR(gpu->instance->instance, gpu->device->surface_handle());
  } else {
    if (gpu->surface_provider) {
      uint64_t raw_surface = 0;
      const auto instance_handle = static_cast<VkInstance>(*gpu->instance->instance);
      HIERRO_RETURN_IF_ERROR(gpu->surface_provider->create_vulkan_surface(
        reinterpret_cast<void*>(instance_handle),
        &raw_surface
      ));
      gpu->surface =
        vk::raii::SurfaceKHR(gpu->instance->instance, reinterpret_cast<VkSurfaceKHR>(raw_surface));
    }
    HIERRO_ASSIGN_OR_RETURN(gpu->device, Device::init(*gpu->instance, *gpu->surface));
  }
  gpu->init_timestamp_support();
  HIERRO_ASSIGN_OR_RETURN(gpu->allocator, Allocator::init(*gpu->instance, *gpu->device));
  HIERRO_RETURN_IF_ERROR(gpu->create_single_time_pool());
  return gpu;
}

hierro::StatusOr<std::unique_ptr<GpuContext>>
GpuContext::init_headless(Extent2D extent, Format format) {
  GpuHeadlessDesc desc;
  desc.extent = extent;
  desc.format = format;
  return GpuContext::init_headless(desc);
}

hierro::StatusOr<std::unique_ptr<GpuContext>>
GpuContext::init_headless(const GpuHeadlessDesc& desc) {
  if (desc.extent.width == 0 || desc.extent.height == 0) {
    return hierro::InvalidArgument("GpuContext::init_headless: extent must be non-zero");
  }
  auto gpu = std::make_unique<GpuContext>();
  gpu->headless_extent = desc.extent;
  gpu->headless_format = desc.format;
  HIERRO_ASSIGN_OR_RETURN(gpu->instance, Instance::init(nullptr, desc.extra_instance_extensions));
  DeviceInitOptions options;
  options.extra_device_extensions = desc.extra_device_extensions;
  options.optional_device_extensions = desc.optional_device_extensions;
  options.physical_device_selector = desc.physical_device_selector;
  HIERRO_ASSIGN_OR_RETURN(gpu->device, Device::init(*gpu->instance, nullptr, std::move(options)));
  gpu->init_timestamp_support();
  HIERRO_ASSIGN_OR_RETURN(gpu->allocator, Allocator::init(*gpu->instance, *gpu->device));
  HIERRO_RETURN_IF_ERROR(gpu->create_single_time_pool());
  return gpu;
}

GpuContext::~GpuContext() {
  if (this->device && *this->device->device) {
    this->device->device.waitIdle();
  }
}

SampleCount GpuContext::clamp_sample_count(SampleCount requested) const {
  const auto limits = this->device->physical_device.getProperties().limits;
  const auto supported = limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts;
  const auto has = [&supported](vk::SampleCountFlagBits count) {
    return (supported & count) != vk::SampleCountFlags {};
  };
  const uint32_t wanted = static_cast<uint32_t>(requested);
  if (wanted >= 8 && has(vk::SampleCountFlagBits::e8)) {
    return SampleCount::e8;
  }
  if (wanted >= 4 && has(vk::SampleCountFlagBits::e4)) {
    return SampleCount::e4;
  }
  if (wanted >= 2 && has(vk::SampleCountFlagBits::e2)) {
    return SampleCount::e2;
  }
  return SampleCount::e1;
}

bool GpuContext::gpu_timings_supported() const {
  return this->timestamps_supported_;
}

float GpuContext::timestamp_period_ns() const {
  return this->timestamp_period_ns_;
}

void GpuContext::init_timestamp_support() {
  this->timestamps_supported_ = false;
  this->timestamp_period_ns_ = 0.f;
  if (!this->device) {
    return;
  }
  const auto properties = this->device->physical_device.getProperties();
  const auto families = this->device->physical_device.getQueueFamilyProperties();
  if (
    this->device->queue_index >= families.size() || properties.limits.timestampPeriod <= 0.f
    || families[this->device->queue_index].timestampValidBits == 0
  ) {
    return;
  }
  this->timestamps_supported_ = true;
  this->timestamp_period_ns_ = properties.limits.timestampPeriod;
}

bool GpuContext::has_surface() const {
  return static_cast<VkSurfaceKHR>(*this->surface) != VK_NULL_HANDLE;
}

hierro::Status GpuContext::wait_for_fence(VkFence fence, std::string_view what) const {
  VkResult result = vkWaitForFences(*this->device->device, 1, &fence, VK_TRUE, UINT64_MAX);
  if (result != VK_SUCCESS) {
    if (result == VK_ERROR_DEVICE_LOST && this->device->device_fault_enabled) {
      log_device_fault(this->device->device);
    }
    return hierro::DeviceError(
      std::string(what) + ": failed to wait for fence: " + std::to_string((int)result)
    );
  }
  return hierro::Ok();
}

hierro::StatusOr<vk::raii::ShaderModule>
GpuContext::create_shader_module(const std::vector<char>& code) const {
  if (code.empty()) {
    return hierro::InvalidArgument("empty shader code");
  }
  if (code.size() % 4 != 0) {
    return hierro::InvalidArgument(
      "shader code size not multiple of 4: " + std::to_string(code.size())
    );
  }
  VkShaderModuleCreateInfo create_info {};
  create_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  create_info.codeSize = code.size();
  create_info.pCode = reinterpret_cast<const uint32_t*>(code.data());
  VkShaderModule raw_module = VK_NULL_HANDLE;
  const VkResult result = vkCreateShaderModule(
    static_cast<VkDevice>(*this->device->device),
    &create_info,
    nullptr,
    &raw_module
  );
  if (result != VK_SUCCESS) {
    return hierro::DeviceError(
      "vkCreateShaderModule failed: " + std::to_string(static_cast<int>(result))
    );
  }
  return vk::raii::ShaderModule(this->device->device, raw_module);
}

hierro::Status GpuContext::create_single_time_pool() {
  auto pool_info = vk::CommandPoolCreateInfo()
                     .setFlags(vk::CommandPoolCreateFlagBits::eTransient)
                     .setQueueFamilyIndex(this->device->queue_index);
  VK_ASSIGN_OR_RETURN(this->single_time_pool_, this->device->device.createCommandPool(pool_info));
  return hierro::Ok();
}

hierro::Status GpuContext::submit_immediate(
  const std::function<hierro::Status(vk::raii::CommandBuffer&)>& record
) {
  auto reset_pool = [&]() -> hierro::Status { return vk_check(this->single_time_pool_.reset({})); };
  auto alloc_info = vk::CommandBufferAllocateInfo()
                      .setCommandPool(this->single_time_pool_)
                      .setLevel(vk::CommandBufferLevel::ePrimary)
                      .setCommandBufferCount(1);
  VK_ASSIGN_OR_RETURN(
    auto command_buffers,
    this->device->device.allocateCommandBuffers(alloc_info)
  );
  auto command_buffer = std::move(command_buffers.front());

  auto begin_info =
    vk::CommandBufferBeginInfo().setFlags(vk::CommandBufferUsageFlagBits::eOneTimeSubmit);
  auto begin_result = vk_check(command_buffer.begin(begin_info));
  if (!begin_result) {
    HIERRO_RETURN_IF_ERROR(reset_pool());
    return begin_result;
  }

  auto record_result = record(command_buffer);
  if (!record_result) {
    // A failed record may leave the command buffer in the recording state;
    // end it before resetting the pool.
    (void)command_buffer.end();
    HIERRO_RETURN_IF_ERROR(reset_pool());
    return record_result;
  }

  auto end_result = vk_check(command_buffer.end());
  if (!end_result) {
    HIERRO_RETURN_IF_ERROR(reset_pool());
    return end_result;
  }

  VK_ASSIGN_OR_RETURN(auto fence, this->device->device.createFence({}));
  auto submit_info = vk::SubmitInfo().setCommandBufferCount(1).setPCommandBuffers(&*command_buffer);
  auto submit_result = this->device->queue.submit(submit_info, *fence);
  if (submit_result != vk::Result::eSuccess) {
    HIERRO_RETURN_IF_ERROR(reset_pool());
    return hierro::DeviceError(
      "single-time command: failed to submit: " + vk::to_string(submit_result)
    );
  }

  auto wait_status = this->wait_for_fence(*fence, "single-time command");
  if (!wait_status) {
    HIERRO_RETURN_IF_ERROR(reset_pool());
    return wait_status;
  }
  return reset_pool();
}

} // namespace hierro
