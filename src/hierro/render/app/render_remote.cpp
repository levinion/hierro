#include "hierro/render/app/render_remote.hpp"

#ifdef HIERRO_HAS_IPC
#include "hierro/core/ecs/events.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/ipc/json_helpers.hpp"
#include "hierro/ipc/remote_plugin.hpp"
#include "hierro/render/app/render_device.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include "hierro/render/app/shader_hot_reload_plugin.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace hierro {
namespace {
  IpcJson extent_array(Extent2D extent) {
    IpcJson::array_t values;
    values.emplace_back(extent.width);
    values.emplace_back(extent.height);
    return IpcJson(std::move(values));
  }

  const char* present_mode_name(PresentMode mode) {
    switch (mode) {
      case PresentMode::eFifo:
        return "fifo";
      case PresentMode::eImmediate:
        return "immediate";
      case PresentMode::eMailbox:
        return "mailbox";
      case PresentMode::eAuto:
        return "auto";
    }
    return "auto";
  }

  bool is_bgra8(Format format) {
    return format == Format::eB8G8R8A8Unorm || format == Format::eB8G8R8A8Srgb;
  }

  bool is_rgba8(Format format) {
    return format == Format::eR8G8B8A8Unorm || format == Format::eR8G8B8A8Srgb;
  }

  bool is_float1(Format format) {
    return format == Format::eR16Sfloat || format == Format::eR32Sfloat;
  }

  bool is_float2(Format format) {
    return format == Format::eR16G16F || format == Format::eR32G32Sfloat;
  }

  bool is_float4(Format format) {
    return format == Format::eR16G16B16A16F || format == Format::eR32G32B32A32F;
  }

  const char* format_name(Format format) {
    switch (format) {
      case Format::eUndefined:
        return "Undefined";
      case Format::eR8Unorm:
        return "R8Unorm";
      case Format::eR8G8B8A8Unorm:
        return "R8G8B8A8Unorm";
      case Format::eR8G8B8A8Srgb:
        return "R8G8B8A8Srgb";
      case Format::eB8G8R8A8Unorm:
        return "B8G8R8A8Unorm";
      case Format::eB8G8R8A8Srgb:
        return "B8G8R8A8Srgb";
      case Format::eR16G16B16A16F:
        return "R16G16B16A16F";
      case Format::eR32G32B32A32F:
        return "R32G32B32A32F";
      case Format::eR32G32Sfloat:
        return "R32G32F";
      case Format::eR32Sfloat:
        return "R32F";
      case Format::eD32Sfloat:
        return "D32F";
      case Format::eD16Unorm:
        return "D16Unorm";
      case Format::eD32SfloatS8Uint:
        return "D32S8";
      case Format::eA2B10G10R10UnormPack32:
        return "A2B10G10R10UnormPack32";
      case Format::eA2R10G10B10UnormPack32:
        return "A2R10G10B10UnormPack32";
      case Format::eR16G16F:
        return "R16G16F";
      case Format::eR8G8Unorm:
        return "R8G8Unorm";
      case Format::eR16Sfloat:
        return "R16F";
    }
    return "Unknown";
  }

  uint8_t linear_to_srgb_byte(float value) {
    if (!std::isfinite(value) || value <= 0.f) {
      return 0;
    }
    const float linear = std::min(value, 1.f);
    const float encoded = linear <= 0.0031308f
      ? 12.92f * linear
      : 1.055f * std::pow(linear, 1.f / 2.4f) - 0.055f;
    return static_cast<uint8_t>(std::lround(std::clamp(encoded, 0.f, 1.f) * 255.f));
  }

  uint8_t tonemap_to_srgb(float raw) {
    const float sanitized = std::isfinite(raw) ? std::max(raw, 0.f) : 0.f;
    return linear_to_srgb_byte(sanitized / (1.f + sanitized));
  }

  struct NumericSummary {
    double mean = 0.0;
    double median = 0.0;
    double p95 = 0.0;
    double min = 0.0;
    double max = 0.0;
  };

  NumericSummary summarize(std::vector<double> values) {
    NumericSummary result;
    if (values.empty()) {
      return result;
    }
    std::sort(values.begin(), values.end());
    double sum = 0.0;
    for (const double value : values) {
      sum += value;
    }
    result.mean = sum / double(values.size());
    result.min = values.front();
    result.max = values.back();
    const size_t count = values.size();
    result.median = count % 2 == 1
      ? values[count / 2]
      : (values[count / 2 - 1] + values[count / 2]) * 0.5;
    const size_t p95_index = std::min(
      count - 1,
      static_cast<size_t>(std::ceil(0.95 * double(count))) - 1
    );
    result.p95 = values[p95_index];
    return result;
  }

  IpcJson summary_json(const NumericSummary& summary) {
    IpcJson result;
    result["mean"] = summary.mean;
    result["median"] = summary.median;
    result["p95"] = summary.p95;
    result["min"] = summary.min;
    result["max"] = summary.max;
    return result;
  }

  std::string format_unsupported(Format format) {
    return std::to_string(static_cast<uint32_t>(format));
  }
} // namespace

void register_render_remote_methods(RemoteServer& remote) {
  remote.register_method(
    "render/stats",
    [](World& world, const IpcJson&) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/stats requires RenderDevice");
      }
      const auto* stats = world.try_resource<FrameStats>();
      auto& renderer = render->get_renderer();
      auto& graph = render->graph();
      IpcJson result;
      result["fps_avg"] = stats ? double(stats->fps_avg) : 0.0;
      result["fps_min"] = stats ? double(stats->fps_min) : 0.0;
      result["fps_max"] = stats ? double(stats->fps_max) : 0.0;
      result["frame_ms"] = stats ? double(stats->frame_ms) : 0.0;
      result["cpu_update_ms"] = stats ? double(stats->cpu_update_ms) : 0.0;
      result["cpu_extract_ms"] = stats ? double(stats->cpu_extract_ms) : 0.0;
      result["cpu_render_ms"] = stats ? double(stats->cpu_render_ms) : 0.0;
      const auto cpu_timings = renderer.cpu_timings();
      result["render_wait_ms"] = double(cpu_timings.wait_ms);
      result["render_record_ms"] = double(cpu_timings.record_ms);
      result["render_submit_ms"] = double(cpu_timings.submit_ms);
      result["render_present_ms"] = double(cpu_timings.present_ms);
      result["headless"] = renderer.is_headless();
      result["display_extent"] = extent_array(renderer.get_extent());
      result["render_extent"] = extent_array(graph.render_extent());
      result["render_scale"] = double(graph.render_scale());
      result["present_mode"] = std::string(present_mode_name(renderer.present_mode()));
      result["gpu_timings_supported"] = renderer.gpu_timings_supported();
      result["gpu_frame_ms"] = double(renderer.gpu_frame_ms());
      result["total_gpu_ms"] = double(renderer.total_gpu_ms());
      const auto resource_stats = render->resources().stats();
      IpcJson resources;
      resources["meshes"] = IpcJson(resource_stats.meshes);
      resources["textures"] = IpcJson(resource_stats.textures);
      resources["buffers"] = IpcJson(resource_stats.buffers);
      result["resources"] = std::move(resources);
      IpcJson::array_t pass_timings;
      for (const auto& timing : renderer.pass_timings()) {
        IpcJson entry;
        entry["name"] = timing.name;
        entry["gpu_ms"] = double(timing.gpu_ms);
        pass_timings.emplace_back(std::move(entry));
      }
      result["pass_timings"] = IpcJson(std::move(pass_timings));
      return result;
    }
  );
  remote.register_method(
    "render/graph",
    [](World& world, const IpcJson&) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/graph requires RenderDevice");
      }
      auto& renderer = render->get_renderer();
      auto& graph = render->graph();
      IpcJson result;
      IpcJson::array_t passes;
      for (const auto& pass : graph.pass_infos()) {
        IpcJson entry;
        entry["name"] = pass.name;
        entry["enabled"] = pass.enabled;
        entry["culled"] = pass.culled;
        passes.emplace_back(std::move(entry));
      }
      result["passes"] = IpcJson(std::move(passes));
      IpcJson::array_t images;
      if (renderer.is_headless()) {
        IpcJson swapchain;
        swapchain["name"] = "swapchain";
        swapchain["format"] = std::string(format_name(graph.image_format(ImageId::swapchain())));
        swapchain["extent"] = extent_array(renderer.get_extent());
        swapchain["samples"] = IpcJson(uint32_t(1));
        images.emplace_back(std::move(swapchain));
      }
      for (const auto& image : graph.debug_images()) {
        IpcJson entry;
        entry["name"] = image.name;
        entry["format"] = std::string(format_name(graph.image_format(image.id)));
        auto extent = RendererInternal::transfer(renderer).image_extent(graph, image.id);
        if (extent) {
          entry["extent"] = extent_array(Extent2D { extent->width, extent->height });
        } else if (const auto fixed = graph.image_extent(image.id); fixed) {
          entry["extent"] = extent_array(*fixed);
        } else {
          entry["extent"] = extent_array(Extent2D { 0, 0 });
        }
        entry["samples"] = IpcJson(static_cast<uint32_t>(graph.image_samples(image.id)));
        images.emplace_back(std::move(entry));
      }
      result["images"] = IpcJson(std::move(images));
      result["diagnostics"] = ipc_json::string_array(graph.diagnostics());
      return result;
    }
  );
  remote.register_method(
    "render/set_resolution",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/set_resolution requires RenderDevice");
      }
      const auto* width = ipc_json::member(params, "width");
      const auto* height = ipc_json::member(params, "height");
      if (!width || !height) {
        return InvalidArgument("render/set_resolution requires width and height");
      }
      const auto parsed_width = ipc_json::uint32(*width);
      const auto parsed_height = ipc_json::uint32(*height);
      if (!parsed_width || !parsed_height) {
        return InvalidArgument("width and height must be non-negative integers");
      }
      const bool native = *parsed_width == 0 && *parsed_height == 0;
      if (!native && (*parsed_width == 0 || *parsed_height == 0)) {
        return InvalidArgument("width and height must both be zero (native) or both positive");
      }
      render->graph().set_render_extent(
        native ? std::nullopt
               : std::optional<Extent2D> { Extent2D { *parsed_width, *parsed_height } }
      );
      IpcJson result;
      result["ok"] = true;
      result["native"] = native;
      return result;
    }
  );
  remote.register_method(
    "render/resize",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/resize requires RenderDevice");
      }
      auto& renderer = render->get_renderer();
      if (!renderer.is_headless()) {
        return Unsupported("render/resize requires headless mode");
      }
      const auto* width = ipc_json::member(params, "width");
      const auto* height = ipc_json::member(params, "height");
      if (!width || !height) {
        return InvalidArgument("render/resize requires width and height");
      }
      const auto parsed_width = ipc_json::uint32(*width);
      const auto parsed_height = ipc_json::uint32(*height);
      if (!parsed_width || !parsed_height) {
        return InvalidArgument("width and height must be non-negative integers");
      }
      if (*parsed_width == 0 || *parsed_height == 0) {
        return InvalidArgument("render/resize width and height must be non-zero");
      }
      const Extent2D extent { *parsed_width, *parsed_height };
      HIERRO_RETURN_IF_ERROR(renderer.resize_headless(extent));
      if (
        auto* provider = world.try_resource<std::shared_ptr<SurfaceProvider>>();
        provider && *provider
      ) {
        if (auto* headless = dynamic_cast<HeadlessSurfaceProvider*>(provider->get())) {
          headless->set_extent(extent);
        }
      }
      world.send_event(SurfaceResized { extent.width, extent.height });
      IpcJson result;
      result["ok"] = true;
      result["width"] = IpcJson(extent.width);
      result["height"] = IpcJson(extent.height);
      return result;
    }
  );
  remote.register_method(
    "render/set_scale",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/set_scale requires RenderDevice");
      }
      HIERRO_ASSIGN_OR_RETURN(
        const auto scale_value,
        ipc_json::optional_positive_float(params, "scale")
      );
      if (!scale_value) {
        return InvalidArgument("render/set_scale requires a numeric scale");
      }
      const float scale = *scale_value;
      if (scale < 0.25f || scale > 2.0f) {
        return InvalidArgument("render/set_scale scale must be within [0.25, 2.0]");
      }
      auto& graph = render->graph();
      graph.set_render_scale(scale);
      IpcJson result;
      result["ok"] = true;
      result["scale"] = double(graph.render_scale());
      result["render_extent"] = extent_array(graph.render_extent());
      return result;
    }
  );
  remote.register_method(
    "render/set_present_mode",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/set_present_mode requires RenderDevice");
      }
      HIERRO_ASSIGN_OR_RETURN(
        const auto mode_text,
        ipc_json::required_string(params, "mode")
      );
      PresentMode mode {};
      if (mode_text == "fifo") {
        mode = PresentMode::eFifo;
      } else if (mode_text == "immediate") {
        mode = PresentMode::eImmediate;
      } else if (mode_text == "mailbox") {
        mode = PresentMode::eMailbox;
      } else if (mode_text == "auto") {
        mode = PresentMode::eAuto;
      } else {
        return InvalidArgument("unknown present mode: " + mode_text);
      }
      HIERRO_RETURN_IF_ERROR(render->get_renderer().set_present_mode(mode));
      IpcJson result;
      result["ok"] = true;
      result["mode"] = mode_text;
      return result;
    }
  );
  remote.register_method(
    "render/reload_shaders",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/reload_shaders requires RenderDevice");
      }
      HIERRO_ASSIGN_OR_RETURN(const auto force_value, ipc_json::optional_bool(params, "force"));
      const bool force = force_value.value_or(false);
      auto& renderer = render->get_renderer();
      uint32_t reloaded = 0;
      uint32_t failed = 0;
      std::string last_error;
      auto result = renderer.reload_modified_pipelines(force);
      if (!result) {
        failed = 1;
        last_error = result.error().message;
      } else {
        reloaded = result->reloaded_pipelines;
        failed = result->failed_pipelines;
        last_error = result->last_error;
      }
      if (auto* status = world.try_resource<ShaderHotReloadStatus>(); status) {
        status->last_reloaded_count = reloaded;
        status->last_failed_count = failed;
        status->last_error = last_error;
        status->total_reloads += reloaded;
      }
      IpcJson result_json;
      result_json["ok"] = failed == 0;
      result_json["reloaded"] = IpcJson(reloaded);
      result_json["failed"] = IpcJson(failed);
      result_json["last_error"] = last_error;
      return result_json;
    }
  );
  remote.register_method(
    "render/screenshot",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/screenshot requires RenderDevice");
      }
      HIERRO_ASSIGN_OR_RETURN(const auto path, ipc_json::required_string(params, "path"));
      if (path.empty()) {
        return InvalidArgument("render/screenshot 'path' must not be empty");
      }
      auto& renderer = render->get_renderer();
      auto& graph = render->graph();
      std::string image_name = "swapchain";
      ImageId target = ImageId::swapchain();
      HIERRO_ASSIGN_OR_RETURN(const auto image_value, ipc_json::optional_string(params, "image"));
      if (image_value && !image_value->empty() && *image_value != "swapchain") {
        bool found = false;
        for (const auto& entry : graph.debug_images()) {
          if (entry.name == *image_value) {
            target = entry.id;
            image_name = *image_value;
            found = true;
            break;
          }
        }
        if (!found) {
          return InvalidArgument("render/screenshot: unknown image '" + *image_value + "'");
        }
      }
      if (target == ImageId::swapchain() && !renderer.is_headless()) {
        return FailedPrecondition(
          "render/screenshot: windowed swapchain capture is unsupported; "
          "specify an offscreen image name or run in headless mode"
        );
      }
      const Format format = graph.image_format(target);
      HIERRO_ASSIGN_OR_RETURN(
        auto vk_extent,
        RendererInternal::transfer(renderer).image_extent(graph, target)
      );
      const uint32_t width = vk_extent.width;
      const uint32_t height = vk_extent.height;
      if (width == 0 || height == 0) {
        return Internal("render/screenshot: image has zero extent");
      }
      if (
        width > uint32_t(std::numeric_limits<int>::max())
        || height > uint32_t(std::numeric_limits<int>::max())
        || uint64_t(width) > uint64_t(std::numeric_limits<int>::max()) / 4u
      ) {
        return ResourceExhausted("render/screenshot: image is too large to encode");
      }
      std::vector<uint8_t> pixels;
      const size_t pixel_count = size_t(width) * height;
      if (is_rgba8(format) || is_bgra8(format)) {
        HIERRO_ASSIGN_OR_RETURN(auto image, renderer.readback_image(target));
        if (image.width != width || image.height != height) {
          return Internal("render/screenshot: readback extent mismatch");
        }
        pixels = std::move(image.pixels);
        if (is_bgra8(format)) {
          for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
            std::swap(pixels[i], pixels[i + 2]);
          }
        }
      } else if (format == Format::eR8Unorm) {
        HIERRO_ASSIGN_OR_RETURN(auto raw, renderer.readback<uint8_t>(target));
        if (raw.size() < pixel_count) {
          return Internal("render/screenshot: R8 readback size mismatch");
        }
        pixels.resize(pixel_count * 4);
        for (size_t i = 0; i < pixel_count; ++i) {
          pixels[i * 4 + 0] = raw[i];
          pixels[i * 4 + 1] = raw[i];
          pixels[i * 4 + 2] = raw[i];
          pixels[i * 4 + 3] = 255;
        }
      } else if (format == Format::eR8G8Unorm) {
        HIERRO_ASSIGN_OR_RETURN(auto raw, renderer.readback<uint8_t>(target));
        if (raw.size() < pixel_count * 2) {
          return Internal("render/screenshot: RG8 readback size mismatch");
        }
        pixels.resize(pixel_count * 4);
        for (size_t i = 0; i < pixel_count; ++i) {
          pixels[i * 4 + 0] = raw[i * 2 + 0];
          pixels[i * 4 + 1] = raw[i * 2 + 1];
          pixels[i * 4 + 2] = 0;
          pixels[i * 4 + 3] = 255;
        }
      } else if (is_float1(format)) {
        HIERRO_ASSIGN_OR_RETURN(auto floats, renderer.readback<float>(target));
        if (floats.size() < pixel_count) {
          return Internal("render/screenshot: float R readback size mismatch");
        }
        pixels.resize(pixel_count * 4);
        for (size_t i = 0; i < pixel_count; ++i) {
          const uint8_t gray = tonemap_to_srgb(floats[i]);
          pixels[i * 4 + 0] = gray;
          pixels[i * 4 + 1] = gray;
          pixels[i * 4 + 2] = gray;
          pixels[i * 4 + 3] = 255;
        }
      } else if (is_float2(format)) {
        HIERRO_ASSIGN_OR_RETURN(auto floats, renderer.readback<float>(target));
        if (floats.size() < pixel_count * 2) {
          return Internal("render/screenshot: float RG readback size mismatch");
        }
        pixels.resize(pixel_count * 4);
        for (size_t i = 0; i < pixel_count; ++i) {
          pixels[i * 4 + 0] = tonemap_to_srgb(floats[i * 2 + 0]);
          pixels[i * 4 + 1] = tonemap_to_srgb(floats[i * 2 + 1]);
          pixels[i * 4 + 2] = 0;
          pixels[i * 4 + 3] = 255;
        }
      } else if (is_float4(format)) {
        HIERRO_ASSIGN_OR_RETURN(auto floats, renderer.readback<float>(target));
        if (floats.size() < pixel_count * 4) {
          return Internal("render/screenshot: float readback size mismatch");
        }
        pixels.resize(pixel_count * 4);
        for (size_t i = 0; i < pixel_count; ++i) {
          for (size_t channel = 0; channel < 3; ++channel) {
            pixels[i * 4 + channel] = tonemap_to_srgb(floats[i * 4 + channel]);
          }
          pixels[i * 4 + 3] = 255;
        }
      } else {
        return Unsupported(
          "render/screenshot: unsupported image format " + format_unsupported(format)
        );
      }
      const auto parent = std::filesystem::path(path).parent_path();
      if (!parent.empty()) {
        std::error_code error;
        std::filesystem::create_directories(parent, error);
        if (error) {
          return IoError(
            "render/screenshot: cannot create parent directory '" + parent.string()
            + "': " + error.message()
          );
        }
      }
      if (
        stbi_write_png(
          path.c_str(),
          int(width),
          int(height),
          4,
          pixels.data(),
          int(width * 4u)
        ) == 0
      ) {
        return IoError("render/screenshot: failed to write PNG '" + path + "'");
      }
      IpcJson result;
      result["ok"] = true;
      result["path"] = path;
      result["image"] = image_name;
      result["width"] = IpcJson(width);
      result["height"] = IpcJson(height);
      return result;
    }
  );
  remote.register_method(
    "render/benchmark",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return FailedPrecondition("render/benchmark requires RenderDevice");
      }
      uint32_t warmup = 15;
      uint32_t frames = 60;
      if (const auto* warmup_value = ipc_json::member(params, "warmup"); warmup_value) {
        const auto parsed = ipc_json::uint32(*warmup_value);
        if (!parsed) {
          return InvalidArgument("render/benchmark 'warmup' must be a non-negative integer");
        }
        warmup = *parsed;
      }
      if (warmup > 500) {
        return InvalidArgument("render/benchmark 'warmup' must be at most 500");
      }
      if (const auto* frames_value = ipc_json::member(params, "frames"); frames_value) {
        const auto parsed = ipc_json::uint32(*frames_value);
        if (!parsed) {
          return InvalidArgument("render/benchmark 'frames' must be an integer in [1, 1000]");
        }
        frames = *parsed;
      }
      if (frames < 1 || frames > 1000) {
        return InvalidArgument("render/benchmark 'frames' must be in [1, 1000]");
      }
      auto& renderer = render->get_renderer();
      auto& graph = render->graph();
      for (uint32_t i = 0; i < warmup; ++i) {
        HIERRO_RETURN_IF_ERROR(renderer.render_frame());
      }
      std::vector<double> gpu_frames;
      std::vector<double> total_gpu;
      std::vector<std::string> pass_order;
      std::unordered_map<std::string, std::vector<double>> pass_samples;
      gpu_frames.reserve(frames);
      total_gpu.reserve(frames);
      for (uint32_t i = 0; i < frames; ++i) {
        HIERRO_RETURN_IF_ERROR(renderer.render_frame());
        gpu_frames.push_back(double(renderer.gpu_frame_ms()));
        total_gpu.push_back(double(renderer.total_gpu_ms()));
        for (const auto& timing : renderer.pass_timings()) {
          auto found = pass_samples.find(timing.name);
          if (found == pass_samples.end()) {
            pass_order.push_back(timing.name);
            found = pass_samples.emplace(timing.name, std::vector<double> {}).first;
          }
          found->second.push_back(double(timing.gpu_ms));
        }
      }
      IpcJson result;
      result["warmup"] = IpcJson(warmup);
      result["frames"] = IpcJson(frames);
      result["headless"] = renderer.is_headless();
      result["render_extent"] = extent_array(graph.render_extent());
      result["display_extent"] = extent_array(renderer.get_extent());
      result["render_scale"] = double(graph.render_scale());
      result["gpu_frame_ms"] = summary_json(summarize(std::move(gpu_frames)));
      result["total_gpu_ms"] = summary_json(summarize(std::move(total_gpu)));
      IpcJson::array_t passes;
      passes.reserve(pass_order.size());
      for (const auto& name : pass_order) {
        const auto summary = summarize(pass_samples[name]);
        IpcJson entry;
        entry["name"] = name;
        entry["mean_ms"] = summary.mean;
        entry["median_ms"] = summary.median;
        entry["p95_ms"] = summary.p95;
        passes.emplace_back(std::move(entry));
      }
      result["passes"] = IpcJson(std::move(passes));
      return result;
    }
  );
}
} // namespace hierro
#endif
