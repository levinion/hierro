#include "hierro/render/rhi/renderer.hpp"
#include "hierro/render/app/render_resolution.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/vulkan/graph/frame_scheduler.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/graph/render_graph_internal.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/render/vulkan/device/swapchain.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/app/vertex.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/base/status.hpp"
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <string_view>
#include <unordered_set>

namespace hierro {
namespace {
  std::string pipeline_cache_key(const PipelineDesc& desc) {
    std::string key = desc.shader.string();
    key += desc.compute ? "|c|" : "|g|";
    for (auto format : desc.color_formats) {
      key += std::to_string(static_cast<uint32_t>(format));
      key += ',';
    }
    key += '|';
    key += std::to_string(static_cast<uint32_t>(desc.depth_format));
    key += '|';

    const auto& graphics = desc.graphics;
    key += std::to_string(static_cast<uint32_t>(graphics.cull_mode));
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.front_face));
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.polygon_mode));
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.depth_compare));
    key += ',';
    key += graphics.depth_test ? '1' : '0';
    key += graphics.depth_write ? '1' : '0';
    key += ',';
    key += graphics.depth_bias ? '1' : '0';
    key += ',';
    key += std::to_string(graphics.depth_bias_constant);
    key += ',';
    key += std::to_string(graphics.depth_bias_slope);
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.blend));
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.samples));
    key += ',';
    auto append_string = [&key](const std::string& value) {
      key += std::to_string(value.size());
      key += ':';
      key += value;
      key += ';';
    };
    append_string(graphics.vertex_entry);
    append_string(graphics.fragment_entry);
    append_string(desc.compute_entry);
    return key;
  }

  PresentMode present_mode_from_environment() {
    const char* value = std::getenv("HIERRO_PRESENT_MODE");
    if (!value || value[0] == '\0') {
      return PresentMode::eFifo;
    }
    if (const auto parsed = parse_present_mode(value); parsed) {
      return *parsed;
    }
    HIERRO_LOG_WARN("render", "Ignoring invalid HIERRO_PRESENT_MODE; using fifo");
    return PresentMode::eFifo;
  }

  std::optional<Extent2D> render_resolution_from_environment() {
    const char* value = std::getenv("HIERRO_RENDER_RESOLUTION");
    if (!value || value[0] == '\0') {
      return std::nullopt;
    }
    const auto parsed = parse_render_resolution(value);
    if (!parsed.valid) {
      HIERRO_LOG_WARN(
        "render",
        "Ignoring invalid HIERRO_RENDER_RESOLUTION '{}'; using native resolution",
        value
      );
      return std::nullopt;
    }
    return parsed.extent;
  }

  vk::SamplerCreateInfo sampler_create_info(Sampler::Preset preset) {
    switch (preset) {
      case Sampler::Preset::eLinearClamp:
        return vk::SamplerCreateInfo()
          .setMagFilter(vk::Filter::eLinear)
          .setMinFilter(vk::Filter::eLinear)
          .setMipmapMode(vk::SamplerMipmapMode::eLinear)
          .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
          .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
          .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
          .setMaxLod(vk::LodClampNone);
    }
    return vk::SamplerCreateInfo();
  }
} // namespace

Renderer::Renderer() = default;

Renderer::~Renderer() {
  if (this->impl_ && this->impl_->scheduler) {
    this->impl_->scheduler->wait_idle();
    this->impl_->scheduler->reset_swapchain();
  }
}

hierro::StatusOr<std::unique_ptr<Renderer>>
Renderer::init(std::shared_ptr<SurfaceProvider> provider) {
  std::unique_ptr<Renderer> renderer(new Renderer());
  renderer->impl_ = std::make_unique<Impl>();
  auto& impl = *renderer->impl_;
  HIERRO_ASSIGN_OR_RETURN(impl.gpu, GpuContext::init(std::move(provider)));
  HIERRO_ASSIGN_OR_RETURN(impl.descriptors, DescriptorBackend::create(*impl.gpu));
  impl.scheduler = std::make_unique<FrameScheduler>(*impl.gpu);
  impl.scheduler->set_initial_present_mode(present_mode_from_environment());
  HIERRO_RETURN_IF_ERROR(impl.scheduler->init());
  impl.transfer = std::make_unique<TransferManager>(*impl.gpu);
  impl.scheduler->set_transfer(impl.transfer.get());
  impl.graph = std::make_unique<RenderGraph>(*renderer);
  impl.graph->set_render_extent(render_resolution_from_environment());
  impl.resources =
    ResourceManagerInternal::create(*impl.gpu, *impl.transfer, *impl.descriptors, *impl.scheduler);
  return renderer;
}

hierro::StatusOr<std::unique_ptr<Renderer>>
Renderer::init_headless(Extent2D extent, Format format) {
  GpuHeadlessDesc desc;
  desc.extent = extent;
  desc.format = format;
  return RendererInternal::init_headless(desc);
}

hierro::StatusOr<std::unique_ptr<Renderer>>
RendererInternal::init_headless(const GpuHeadlessDesc& desc) {
  std::unique_ptr<Renderer> renderer(new Renderer());
  renderer->impl_ = std::make_unique<Renderer::Impl>();
  auto& impl = *renderer->impl_;
  HIERRO_ASSIGN_OR_RETURN(impl.gpu, GpuContext::init_headless(desc));
  HIERRO_ASSIGN_OR_RETURN(impl.descriptors, DescriptorBackend::create(*impl.gpu));
  impl.scheduler = std::make_unique<FrameScheduler>(*impl.gpu);
  HIERRO_RETURN_IF_ERROR(impl.scheduler->init());
  impl.transfer = std::make_unique<TransferManager>(*impl.gpu);
  impl.scheduler->set_transfer(impl.transfer.get());
  impl.graph = std::make_unique<RenderGraph>(*renderer);
  impl.graph->set_render_extent(render_resolution_from_environment());
  impl.resources =
    ResourceManagerInternal::create(*impl.gpu, *impl.transfer, *impl.descriptors, *impl.scheduler);
  return renderer;
}

RenderGraph& Renderer::graph() {
  return *this->impl_->graph;
}

ResourceManager& Renderer::resources() {
  return *this->impl_->resources;
}

bool Renderer::has_surface() const {
  return this->impl_ && this->impl_->gpu && this->impl_->gpu->has_surface();
}

bool Renderer::is_headless() const {
  return !this->has_surface();
}

bool Renderer::ray_query_enabled() const {
  return this->impl_ && this->impl_->gpu && this->impl_->gpu->device
    && this->impl_->gpu->device->ray_query_enabled;
}

bool Renderer::supports_multi_draw_indirect() const {
  return this->impl_ && this->impl_->gpu && this->impl_->gpu->device
    && this->impl_->gpu->device->multi_draw_indirect_enabled;
}

bool Renderer::supports_draw_indirect_first_instance() const {
  return this->impl_ && this->impl_->gpu && this->impl_->gpu->device
    && this->impl_->gpu->device->draw_indirect_first_instance_enabled;
}

bool Renderer::supports_draw_indirect_count() const {
  return this->impl_ && this->impl_->gpu && this->impl_->gpu->device
    && this->impl_->gpu->device->draw_indirect_count_enabled;
}

hierro::StatusOr<uint32_t>
Renderer::register_acceleration_structure(const AccelerationStructure& tlas) {
  if (!this->ray_query_enabled()) {
    return hierro::Unsupported("hardware ray query is not enabled on this device");
  }
  if (!tlas.is_top_level()) {
    return hierro::InvalidArgument("register_acceleration_structure requires a TLAS");
  }
  const uint32_t index = this->impl_->descriptors->alloc_acceleration_structure(tlas);
  if (index == UINT32_MAX) {
    return hierro::ResourceExhausted("acceleration-structure descriptor table is full");
  }
  return index;
}

hierro::Status
Renderer::update_acceleration_structure(uint32_t index, const AccelerationStructure& tlas) {
  if (index == UINT32_MAX) {
    return hierro::InvalidArgument("update_acceleration_structure: invalid index");
  }
  if (!tlas.is_top_level()) {
    return hierro::InvalidArgument("update_acceleration_structure requires a TLAS");
  }
  return this->impl_->descriptors->update_acceleration_structure(index, tlas);
}

void Renderer::unregister_acceleration_structure(uint32_t index) {
  if (this->impl_ && this->impl_->descriptors) {
    this->impl_->descriptors->free_acceleration_structure(index);
  }
}

SampleCount Renderer::clamp_sample_count(SampleCount requested) const {
  return this->impl_->gpu->clamp_sample_count(requested);
}

hierro::Extent2D Renderer::get_extent() const {
  if (auto* swapchain = this->impl_->scheduler->swapchain()) {
    return { swapchain->extent.width, swapchain->extent.height };
  }
  if (this->impl_->gpu->surface_provider) {
    return this->impl_->gpu->surface_provider->extent();
  }
  return this->impl_->gpu->headless_extent;
}

hierro::Status Renderer::resize_headless(hierro::Extent2D extent) {
  if (extent.width == 0 || extent.height == 0) {
    return hierro::InvalidArgument("Renderer::resize_headless: extent must be non-zero");
  }
  if (this->has_surface()) {
    return hierro::Unsupported("Renderer::resize_headless: renderer has a swapchain");
  }
  this->impl_->scheduler->wait_idle();
  this->impl_->gpu->headless_extent = extent;
  HIERRO_RETURN_IF_ERROR(this->impl_->scheduler->recreate_headless_output());
  auto& graph_impl = RenderGraphInternal::get(*this->impl_->graph);
  graph_impl.reset_swapchain_states();
  graph_impl.clear_frame_plan_cache();
  return hierro::Ok();
}

hierro::Status Renderer::enable_occlusion_queries(uint32_t capacity) {
  return this->impl_->scheduler->enable_occlusion_queries(capacity);
}

uint32_t Renderer::occlusion_query_capacity() const {
  return this->impl_->scheduler->occlusion_query_capacity();
}

const OcclusionQueryResults& Renderer::occlusion_results() const {
  return this->impl_->scheduler->occlusion_results();
}

uint64_t Renderer::current_occlusion_generation() const {
  return this->impl_->scheduler->current_occlusion_generation();
}

bool Renderer::gpu_timings_supported() const {
  return this->impl_->scheduler->gpu_timings_supported();
}

const std::vector<PassTiming>& Renderer::pass_timings() const {
  return this->impl_->scheduler->pass_timings();
}

float Renderer::total_gpu_ms() const {
  return this->impl_->scheduler->total_gpu_ms();
}

RenderCpuTimings Renderer::cpu_timings() const {
  return this->impl_ && this->impl_->scheduler ? this->impl_->scheduler->cpu_timings()
                                               : RenderCpuTimings {};
}

float Renderer::gpu_frame_ms() const {
  return this->impl_ && this->impl_->scheduler ? this->impl_->scheduler->gpu_frame_ms() : 0.f;
}

hierro::Status Renderer::upload_textures(std::span<const TextureUpload> uploads) {
  return this->impl_->transfer->upload_textures(uploads, *this->impl_->graph);
}

uint64_t Renderer::last_submitted_serial() const {
  return this->impl_ && this->impl_->scheduler ? this->impl_->scheduler->last_submitted_serial()
                                               : 0;
}

void Renderer::defer_release(uint64_t serial, MoveOnlyFunction<void()> callback) {
  if (this->impl_ && this->impl_->scheduler && callback) {
    this->impl_->scheduler->defer_release_at(serial, std::move(callback));
  }
}

void Renderer::defer_release(MoveOnlyFunction<void()> callback) {
  this->defer_release(this->last_submitted_serial(), std::move(callback));
}

size_t Renderer::collect_released() {
  return this->impl_ && this->impl_->scheduler ? this->impl_->scheduler->collect_released() : 0;
}

size_t Renderer::pending_release_count() const {
  return this->impl_ && this->impl_->scheduler
    ? this->impl_->scheduler->pending_release_count()
    : 0;
}

bool Renderer::has_pending_releases() const {
  return this->pending_release_count() != 0;
}

hierro::Status Renderer::wait_serial(uint64_t serial, uint64_t timeout_ns) {
  if (!this->impl_ || !this->impl_->scheduler) {
    return hierro::NotInitialized("Renderer::wait_serial: renderer is not initialized");
  }
  return this->impl_->scheduler->wait_serial(serial, timeout_ns);
}

hierro::Status Renderer::readback_region(
  ImageId id,
  Rect2D region,
  std::span<uint8_t> dst,
  uint32_t dst_stride
) {
  if (!this->impl_ || !this->impl_->transfer || !this->impl_->graph) {
    return hierro::NotInitialized("Renderer::readback_region: renderer is not initialized");
  }
  return this->impl_->transfer->readback_region(id, region, dst, dst_stride, *this->impl_->graph);
}

hierro::Status Renderer::readback_texture(
  TextureHandle handle,
  Rect2D region,
  std::span<uint8_t> dst,
  uint32_t dst_stride
) {
  if (!this->impl_ || !this->impl_->transfer || !this->impl_->resources) {
    return hierro::NotInitialized("Renderer::readback_texture: renderer is not initialized");
  }
  Texture* texture = this->resources().get(handle);
  if (!texture) {
    return hierro::InvalidArgument("readback_texture: invalid texture handle");
  }
  auto& texture_impl = TextureInternal::get(*texture);
  if (!texture_impl.image || !texture_impl.image->image) {
    return hierro::InvalidArgument("readback_texture: texture has no image");
  }
  if (texture->info().is_cubemap) {
    return hierro::InvalidArgument("readback_texture: cubemap textures are not supported");
  }
  return this->impl_->transfer->readback_texture(*texture, region, dst, dst_stride);
}

hierro::StatusOr<Geometry> Renderer::create_geometry(MeshData parsed) {
  return this->impl_->transfer->upload_geometry(std::move(parsed));
}

hierro::StatusOr<Pipeline*> Renderer::create_pipeline(PipelineDesc desc) {
  return RendererInternal::create_pipeline(*this, std::move(desc));
}

hierro::StatusOr<GpuAddress>
Renderer::alloc_transient(const void* data, size_t size, size_t align) {
  return this->impl_->scheduler->alloc_transient(data, size, align);
}

hierro::StatusOr<uint32_t> Renderer::get_sampler(Sampler sampler) {
  return RendererInternal::get_sampler(*this, sampler);
}

hierro::StatusOr<SampledImage> Renderer::sampled(ImageId id) {
  return RendererInternal::sampled(*this, id);
}

hierro::StatusOr<uint32_t> Renderer::storage(ImageId id) {
  return RendererInternal::storage(*this, id);
}

hierro::Status Renderer::render_frame() {
  return this->impl_->scheduler->render_frame(*this->impl_->graph);
}

void Renderer::wait_idle() {
  if (this->impl_ && this->impl_->scheduler) {
    this->impl_->scheduler->wait_idle();
  }
}

hierro::Status Renderer::recreate_swapchain() {
  return this->impl_->scheduler->recreate_swapchain(*this->impl_->graph);
}

hierro::Status Renderer::set_present_mode(PresentMode mode) {
  return this->impl_->scheduler->set_present_mode(mode, *this->impl_->graph);
}

PresentMode Renderer::present_mode() const {
  return this->impl_ && this->impl_->scheduler
    ? this->impl_->scheduler->present_mode()
    : PresentMode::eFifo;
}

hierro::StatusOr<ShaderReloadResult> Renderer::reload_modified_pipelines(bool force) {
  return RendererInternal::reload_modified_pipelines(*this, force);
}

template<>
hierro::StatusOr<std::vector<std::vector<uint8_t>>>
Renderer::readback_all<uint8_t>(std::span<const ImageId> ids) {
  return this->impl_->transfer->readback_images<uint8_t>(ids, *this->impl_->graph);
}

template<>
hierro::StatusOr<std::vector<std::vector<float>>>
Renderer::readback_all<float>(std::span<const ImageId> ids) {
  return this->impl_->transfer->readback_images<float>(ids, *this->impl_->graph);
}

template<>
hierro::StatusOr<std::vector<uint8_t>> Renderer::readback<uint8_t>(ImageId id) {
  const ImageId ids[] = { id };
  HIERRO_ASSIGN_OR_RETURN(auto planes, this->readback_all<uint8_t>(std::span<const ImageId>(ids, 1)));
  return std::move(planes.front());
}

template<>
hierro::StatusOr<std::vector<float>> Renderer::readback<float>(ImageId id) {
  const ImageId ids[] = { id };
  HIERRO_ASSIGN_OR_RETURN(auto planes, this->readback_all<float>(std::span<const ImageId>(ids, 1)));
  return std::move(planes.front());
}

hierro::StatusOr<ReadbackImage> Renderer::readback_image(ImageId id) {
  HIERRO_ASSIGN_OR_RETURN(auto pixels, this->readback<uint8_t>(id));
  HIERRO_ASSIGN_OR_RETURN(auto extent, this->impl_->transfer->image_extent(*this->impl_->graph, id));
  if (pixels.size() != size_t(extent.width) * extent.height * 4) {
    return hierro::Internal("readback: pixel count doesn't match image extent");
  }
  auto* image = RenderGraphInternal::get(*this->impl_->graph).image_of(id);
  if (!image) {
    return hierro::NotFound("readback: " + this->impl_->graph->describe(id) + " not allocated");
  }
  ReadbackImage readback;
  readback.pixels = std::move(pixels);
  readback.width = extent.width;
  readback.height = extent.height;
  readback.format = from_vk(image->image_view_info.format);
  return readback;
}

Renderer::Impl& RendererInternal::get(Renderer& renderer) {
  return *renderer.impl_;
}

const Renderer::Impl& RendererInternal::get(const Renderer& renderer) {
  return *renderer.impl_;
}

GpuContext& RendererInternal::gpu(Renderer& renderer) {
  return *get(renderer).gpu;
}

DescriptorBackend& RendererInternal::descriptors(Renderer& renderer) {
  return *get(renderer).descriptors;
}

TransferManager& RendererInternal::transfer(Renderer& renderer) {
  return *get(renderer).transfer;
}

FrameScheduler& RendererInternal::scheduler(Renderer& renderer) {
  return *get(renderer).scheduler;
}

RenderGraph& RendererInternal::graph(Renderer& renderer) {
  return *get(renderer).graph;
}

vk::Format RendererInternal::color_format(Renderer& renderer) {
  auto& impl = get(renderer);
  if (auto* swapchain = impl.scheduler->swapchain()) {
    return swapchain->surface_format.format;
  }
  if (impl.gpu->surface_provider) {
    return vk::Format::eB8G8R8A8Srgb;
  }
  return to_vk(impl.gpu->headless_format);
}

hierro::Status RendererInternal::refresh_desc(Renderer& renderer, ImageId id, const Image& image) {
  auto& impl = get(renderer);
  if (auto it = impl.descriptor_cache.sampled.find(id); it != impl.descriptor_cache.sampled.end()) {
    HIERRO_RETURN_IF_ERROR(impl.descriptors->update_image(it->second, image));
  }
  if (auto it = impl.descriptor_cache.storage.find(id); it != impl.descriptor_cache.storage.end()) {
    HIERRO_RETURN_IF_ERROR(impl.descriptors->update_storage_image(it->second, image));
  }
  return hierro::Ok();
}

hierro::StatusOr<uint32_t>
RendererInternal::get_desc(Renderer& renderer, ImageId id, bool storage) {
  auto& impl = get(renderer);
  auto& cache = storage ? impl.descriptor_cache.storage : impl.descriptor_cache.sampled;
  if (auto it = cache.find(id); it != cache.end()) {
    return it->second;
  }
  auto* image = RenderGraphInternal::get(*impl.graph).image_of(id);
  if (!image) {
    return hierro::NotFound("get_desc: " + impl.graph->describe(id) + " not allocated");
  }
  uint32_t index =
    storage ? impl.descriptors->alloc_storage_image(*image) : impl.descriptors->alloc_image(*image);
  if (index == UINT32_MAX) {
    return hierro::ResourceExhausted(
      std::string(storage ? "get_storage_image" : "get_texture") + ": descriptor slots exhausted"
    );
  }
  cache[id] = index;
  return index;
}

hierro::StatusOr<Pipeline*>
RendererInternal::create_pipeline(Renderer& renderer, PipelineDesc desc) {
  auto& impl = get(renderer);
  std::string key = pipeline_cache_key(desc);
  if (auto it = impl.pipelines.find(key); it != impl.pipelines.end()) {
    return it->second.pipeline.get();
  }
  HIERRO_ASSIGN_OR_RETURN(auto resolved_spv, impl.descriptors->resolve_shader_path(desc.shader));
  std::error_code time_error;
  const auto mtime = std::filesystem::last_write_time(resolved_spv, time_error);
  HIERRO_ASSIGN_OR_RETURN(
    auto pipeline,
    create_pipeline_impl(
      *impl.gpu,
      *impl.descriptors,
      desc,
      RendererInternal::color_format(renderer)
    )
  );
  Pipeline* raw = pipeline.get();
  impl.pipelines.emplace(
    std::move(key),
    Renderer::Impl::CachedPipeline {
      .desc = std::move(desc),
      .resolved_spv = std::move(resolved_spv),
      .mtime = time_error ? std::filesystem::file_time_type {} : mtime,
      .disk_present = !time_error,
      .pipeline = std::move(pipeline),
    }
  );
  return raw;
}

hierro::StatusOr<ShaderReloadResult>
RendererInternal::reload_modified_pipelines(Renderer& renderer, bool force) {
  auto& impl = get(renderer);

  struct PendingReload {
    Renderer::Impl::CachedPipeline* entry = nullptr;
    std::unique_ptr<Pipeline> replacement;
    std::filesystem::path resolved_spv;
    std::filesystem::file_time_type mtime {};
    bool disk_present = false;
  };

  ShaderReloadResult result;
  std::vector<PendingReload> pending;
  for (auto& [key, entry] : impl.pipelines) {
    (void)key;
    std::error_code resolve_error;
    const auto resolved = impl.descriptors->resolve_shader_path(entry.desc.shader);
    if (!resolved) {
      ++result.failed_pipelines;
      result.last_error = resolved.error().message;
      continue;
    }
    std::error_code time_error;
    const auto mtime = std::filesystem::last_write_time(*resolved, time_error);
    const bool disk_present = !time_error;
    if (!disk_present && !entry.disk_present) {
      // Embedded-only pipeline: nothing to poll until a disk override appears.
      continue;
    }
    if (
      !force && disk_present == entry.disk_present && *resolved == entry.resolved_spv
      && (!disk_present || mtime == entry.mtime)
    ) {
      continue;
    }
    auto replacement = create_pipeline_impl(
      *impl.gpu,
      *impl.descriptors,
      entry.desc,
      RendererInternal::color_format(renderer)
    );
    if (!replacement) {
      ++result.failed_pipelines;
      result.last_error = replacement.error().message;
      continue;
    }
    pending.push_back(
      PendingReload {
        .entry = &entry,
        .replacement = std::move(*replacement),
        .resolved_spv = *resolved,
        .mtime = disk_present ? mtime : std::filesystem::file_time_type {},
        .disk_present = disk_present,
      }
    );
  }

  if (!pending.empty()) {
    const uint64_t release_serial = impl.scheduler->last_submitted_serial();
    for (auto& item : pending) {
      auto old_impl = PipelineInternal::take_impl(*item.entry->pipeline);
      auto replacement_impl = PipelineInternal::take_impl(*item.replacement);
      PipelineInternal::replace_impl(*item.entry->pipeline, std::move(replacement_impl));
      impl.scheduler->defer_release_at(
        release_serial,
        [old_impl = std::move(old_impl)]() mutable { old_impl.reset(); }
      );
      item.entry->resolved_spv = std::move(item.resolved_spv);
      item.entry->mtime = item.mtime;
      item.entry->disk_present = item.disk_present;
      ++result.reloaded_pipelines;
    }
  }
  return result;
}

hierro::StatusOr<Pipeline*> RendererInternal::create_pipeline_for_pass(
  Renderer& renderer,
  Pass& pass,
  const std::filesystem::path& shader,
  GraphicsPipelineState state
) {
  auto& pass_impl = PassInternal::get(pass);
  if (pass_impl.image_writes.empty()) {
    return hierro::InvalidArgument(
      "create_pipeline: pass '" + pass.name + "' has no write() targets"
    );
  }
  auto& graph_impl = RenderGraphInternal::get(*get(renderer).graph);
  std::unordered_set<ImageId> resolve_targets;
  for (const auto& [target, attachment] : pass_impl.color_attachments) {
    (void)target;
    if (attachment.resolve_target != ImageId{}) {
      resolve_targets.insert(attachment.resolve_target);
    }
  }
  std::vector<Format> colors;
  Format depth = Format::eUndefined;
  for (auto id : pass_impl.image_writes) {
    if (resolve_targets.contains(id)) {
      continue;
    }
    if (id == ImageId::swapchain()) {
      colors.push_back(from_vk(RendererInternal::color_format(renderer)));
      continue;
    }
    if (id.id >= graph_impl.registered_.size() || !graph_impl.registered_[id.id]) {
      continue;
    }
    const auto& entry = *graph_impl.registered_[id.id];
    if (is_depth_vk_format(entry.info.format)) {
      depth = from_vk(entry.info.format);
    } else {
      colors.push_back(from_vk(entry.info.format));
    }
  }
  PipelineDesc desc;
  desc.shader = shader;
  desc.color_formats = std::move(colors);
  desc.depth_format = depth;
  desc.graphics = std::move(state);
  return RendererInternal::create_pipeline(renderer, std::move(desc));
}

void RendererInternal::push_data(
  Renderer& renderer,
  vk::raii::CommandBuffer& command_buffer,
  const void* data,
  size_t size
) {
  if (data == nullptr || size == 0 || size > 128 || (size % 4) != 0) {
    hierro::log::error("render", "Renderer::push_data: invalid push data ({} bytes)", size);
    return;
  }
  get(renderer).descriptors->push_data(command_buffer, data, size);
}

void RendererInternal::on_bind_pipeline(
  Renderer& renderer,
  vk::raii::CommandBuffer& command_buffer,
  vk::PipelineBindPoint bind_point
) {
  get(renderer).descriptors->on_bind_pipeline(command_buffer, bind_point);
}

hierro::StatusOr<uint32_t> RendererInternal::get_sampler(Renderer& renderer, Sampler sampler) {
  uint32_t index = get(renderer).descriptors->alloc_sampler(sampler_create_info(sampler.preset()));
  if (index == UINT32_MAX) {
    return hierro::ResourceExhausted("get_sampler: descriptor slots exhausted");
  }
  return index;
}

hierro::StatusOr<SampledImage> RendererInternal::sampled(Renderer& renderer, ImageId id) {
  auto& impl = get(renderer);
  if (auto* entry = RenderGraphInternal::get(*impl.graph).find(id); entry && entry->texture) {
    HIERRO_ASSIGN_OR_RETURN(auto handles, entry->texture->handles());
    return SampledImage { handles.texture, handles.sampler };
  }
  HIERRO_ASSIGN_OR_RETURN(auto image, RendererInternal::get_desc(renderer, id, false));
  HIERRO_ASSIGN_OR_RETURN(auto sampler, RendererInternal::get_sampler(renderer, Sampler::linear_clamp()));
  return SampledImage { image, sampler };
}

hierro::StatusOr<uint32_t> RendererInternal::storage(Renderer& renderer, ImageId id) {
  return RendererInternal::get_desc(renderer, id, true);
}

hierro::StatusOr<GpuAddress>
RendererInternal::alloc_transient(Renderer& renderer, const void* data, size_t size, size_t align) {
  return get(renderer).scheduler->alloc_transient(data, size, align);
}

void RendererInternal::invalidate_graph(Renderer& renderer) {
  RenderGraphInternal::get(*get(renderer).graph).invalidate_schedule();
}

hierro::StatusOr<vk::raii::ShaderModule>
RendererInternal::create_shader_module(Renderer& renderer, const std::vector<char>& code) {
  return get(renderer).gpu->create_shader_module(code);
}

} // namespace hierro
