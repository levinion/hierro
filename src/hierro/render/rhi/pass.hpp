#pragma once

#include "hierro/render/rhi/pipeline.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/core/base/status.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

namespace hierro {

class RenderContext;
class Renderer;

enum class LoadOp : uint8_t { eClear, eLoad, eDontCare };

struct ColorAttachment {
  ImageId target = ImageId{};
  LoadOp load_op = LoadOp::eClear;
  std::array<float, 4> clear_color { 0.f, 0.f, 0.f, 1.f };
  ImageId resolve_target = ImageId{};
};

struct DepthAttachment {
  ImageId target = ImageId{};
  LoadOp load_op = LoadOp::eClear;
  float clear_depth = 1.f;
  uint32_t clear_stencil = 0;
};

class Pass {
public:
  explicit Pass(std::string name);
  ~Pass();
  Pass(const Pass&) = delete;
  Pass& operator=(const Pass&) = delete;
  Pass(Pass&&) noexcept;
  Pass& operator=(Pass&&) noexcept;

  std::string name;

  PassId id() const {
    return this->id_;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass& read(T... id) {
    (this->add_read(id), ...);
    return *this;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass& write(T... id) {
    (this->add_write(id), ...);
    return *this;
  }

  Pass& write_swapchain();

  Pass& write_color(ColorAttachment attachment);
  Pass& write_depth(DepthAttachment attachment);

  template<typename... T>
    requires(... && std::is_same_v<T, BufferId>)
  Pass& read_buffer(T... id) {
    (this->add_read_buffer(id), ...);
    return *this;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, BufferId>)
  Pass& write_buffer(T... id) {
    (this->add_write_buffer(id), ...);
    return *this;
  }

  // Declares an indirect command or count buffer read by a graphics pass.
  template<typename... T>
    requires(... && std::is_same_v<T, BufferId>)
  Pass& read_indirect(T... id) {
    (this->add_read_buffer(id), ...);
    return *this;
  }

  Pass& clear_color(float r, float g, float b, float a);
  Pass& clear_depth(float depth, uint32_t stencil = 0);

  // Load initialized targets; first use and swapchain still clear.
  Pass& preserve();
  Pass& set_preserve(bool enabled);

  Pass& on_execute(std::function<hierro::Status(RenderContext&)> cb);

  // Callback-only compute pass for callers that bind a custom/native pipeline.
  Pass& compute();

  // Explicit order, including forward-declared producers. Rejects foreign
  // passes and cycles before recording.
  Pass& after(Pass& dependency);

  Pass& set_enabled(bool enabled);
  bool enabled() const;

  // Optional declarative ordering phase. Resource hazards between two passes
  // with different phases are scheduled by ascending phase unless an explicit
  // .after(...) path already fixes their order.
  Pass& set_phase(int32_t phase);
  std::optional<int32_t> phase() const;

  // Replaces a transient external read used by runtime inspectors. The id is
  // merged into read() dependencies and invalidates the graph on change.
  Pass& set_dynamic_read(ImageId id);

  // Cached; must be called after write()/read(). Auto-bound before on_execute.
  hierro::Status
  attach_pipeline(const std::filesystem::path& shader, GraphicsPipelineState state = {});
  // Creates a cached pipeline for this pass's attachment formats without
  // replacing pass.pipeline; use with RenderContext::bind_pipeline for variants.
  hierro::StatusOr<Pipeline*>
  create_pipeline(const std::filesystem::path& shader, GraphicsPipelineState state = {});
  // Default entry is compMain; declare accessed images with read()/write().
  hierro::Status
  attach_compute_pipeline(const std::filesystem::path& shader, std::string entry = "compMain");
  // Creates a cached compute pipeline without replacing pass.pipeline; use
  // with RenderContext::bind_pipeline for a software/hardware fallback pair.
  hierro::StatusOr<Pipeline*>
  create_compute_pipeline(const std::filesystem::path& shader, std::string entry = "compMain");

  Pipeline* pipeline = nullptr;

  struct Impl;

private:
  friend struct PassInternal;
  friend class RenderGraph;
  PassId id_ = PassId{};
  void add_read(ImageId id);
  void add_write(ImageId id);
  void add_read_buffer(BufferId id);
  void add_write_buffer(BufferId id);
  void invalidate_graph();
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro
