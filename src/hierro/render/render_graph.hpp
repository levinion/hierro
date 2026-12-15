#pragma once

#include "hierro/render/pass.hpp"
#include "hierro/core/handle.hpp"
#include "hierro/render/resource_id.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

class Buffer;
class Pass;
class Renderer;
class Texture;

class RenderGraph {
public:
  explicit RenderGraph(Renderer& renderer);
  ~RenderGraph();
  RenderGraph(const RenderGraph&) = delete;
  RenderGraph& operator=(const RenderGraph&) = delete;
  RenderGraph(RenderGraph&&) = delete;
  RenderGraph& operator=(RenderGraph&&) = delete;

  // RAW/WAR/WAW hazards retain declaration order unless after() overrides it;
  // an unpaired first read refers to initial or previous-frame contents.
  Pass& add_pass(std::string name);
  // Looks up a pass by stable graph-assigned id.
  Pass* pass(PassId id);
  const Pass* pass(PassId id) const;
  // Looks up a pass by its stable name; returns nullptr when absent.
  Pass* find_pass(std::string_view name);
  const Pass* find_pass(std::string_view name) const;
  // Hardware vkCmdCopyImage pass. Source and destination must have matching
  // format and extent; both must support transfer usage.
  Pass& add_copy_pass(std::string name, ImageId src, ImageId dst);
  ImageId add_color_target(Format format = Format::eUndefined);
  // Fixed-size color target; unaffected by headless resize.
  ImageId add_color_target(Format format, hierro::Extent2D extent);
  ImageId add_color_target(Format format, SampleCount samples);
  ImageId add_depth_target(Format format, SampleCount samples);
  // Dynamic target whose size follows the swapchain/headless extent divided by
  // divisor (clamped to at least one pixel).
  ImageId add_color_target_scaled(Format format, uint32_t divisor);
  ImageId add_storage_target(Format format = Format::eR16G16B16A16F);
  // Dynamic storage target whose size follows the swapchain/headless extent
  // divided by divisor (clamped to at least one pixel).
  ImageId add_storage_target_scaled(Format format, uint32_t divisor);
  // Fixed-size target; unaffected by headless resize.
  ImageId add_storage_target(Format format, hierro::Extent2D extent);
  ImageId add_depth_target(Format format = Format::eD32Sfloat);
  // Fixed-size depth target; unaffected by headless resize.
  ImageId add_depth_target(Format format, hierro::Extent2D extent);

  // Borrows a texture; writes are unsupported.
  ImageId add_texture(std::string_view name, Texture& texture);
  hierro::StatusOr<ImageId> add_texture(std::string_view name, TextureHandle handle);
  // Imports an existing GPU texture into the graph as a read-only image.
  ImageId import_texture(const Texture& texture, std::string_view debug_name = {});
  // Reuses an already registered image id, optionally assigning a debug name.
  ImageId import_texture(ImageId id, std::string_view debug_name = {});
  // Borrows a buffer for graph dependency/barrier tracking.
  BufferId add_buffer(std::string_view name, Buffer& buffer);

  void set_debug_name(ImageId id, std::string_view name);
  void set_debug_name(BufferId id, std::string_view name);

  struct DebugImageEntry {
    std::string name;
    ImageId id = ImageId{};
  };

  // Read-only inspector view of named graph images sorted deterministically.
  std::vector<DebugImageEntry> debug_images() const;
  // Fixed-size targets expose their extent; dynamic/swapchain ids return nullopt.
  std::optional<hierro::Extent2D> image_extent(ImageId id) const;
  Format image_format(ImageId id) const;
  SampleCount image_samples(ImageId id) const;

  // Mark external-consumption roots used by dead-pass culling.
  void export_image(ImageId id);
  void export_buffer(BufferId id);

  bool is_initialized(ImageId id) const;

  // Number of transient graph-owned images currently bound to aliased
  // shared-memory blocks, and the sum of those block sizes in bytes.
  size_t aliased_image_count() const;
  size_t transient_memory_bytes() const;

  // Number of times a FramePlan has been compiled (vs. replayed from the
  // steady-state cache) and whether the last executed frame used a cached plan.
  uint64_t plan_compile_count() const;
  bool last_frame_used_cached_plan() const;

  std::string describe(ImageId id) const;

  struct PassInfo {
    std::string name;
    bool enabled = true;
    bool culled = false;
    std::vector<ImageId> writes;
    PassId id = PassId{};
  };

  void add_diagnostic(std::string message);
  const std::vector<std::string>& diagnostics() const;
  std::vector<PassInfo> pass_infos() const;

  struct Impl;

private:
  friend struct RenderGraphInternal;
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro
