#pragma once

#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/rhi/render_graph.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/scene/scene_targets.hpp"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace hierro {

enum class ColorStageOrder : int32_t {
  Denoise = 100,
  Ssr = 200,
  Ssgi = 300,
  AntiAliasing = 400,
  Custom = 500,
};

struct ColorStageHandle {
  uint32_t index = UINT32_MAX;

  bool valid() const noexcept {
    return this->index != UINT32_MAX;
  }

  bool operator==(const ColorStageHandle&) const noexcept = default;
};

struct ColorStageDesc {
  int32_t order = static_cast<int32_t>(ColorStageOrder::Custom);
  ImageId output {};
  std::vector<PassId> input_passes;
  std::vector<PassId> controlled_passes;
  bool enabled = false;
};

// Ordered HDR scene color stages and their terminal consumers. Plugins register
// stages once during startup and toggle them during RenderExtract; resolve()
// derives the active input chain and updates the graph only on actual changes.
class SceneColorChain {
public:
  ColorStageHandle register_stage(ColorStageDesc desc) {
    const auto index = static_cast<uint32_t>(this->stages_.size());
    Stage stage;
    stage.order = desc.order;
    stage.output = desc.output;
    stage.input_passes = std::move(desc.input_passes);
    stage.controlled_passes = std::move(desc.controlled_passes);
    stage.enabled = desc.enabled;
    this->stages_.push_back(std::move(stage));
    this->order_dirty_ = true;
    return ColorStageHandle { index };
  }

  void register_consumer(PassId pass) {
    if (!pass.valid()) {
      return;
    }
    if (
      std::find(this->consumers_.begin(), this->consumers_.end(), pass) == this->consumers_.end()
    ) {
      this->consumers_.push_back(pass);
    }
  }

  void set_enabled(ColorStageHandle handle, bool enabled) {
    if (handle.valid() && handle.index < this->stages_.size()) {
      this->stages_[handle.index].enabled = enabled;
    }
  }

  bool enabled(ColorStageHandle handle) const {
    return handle.valid() && handle.index < this->stages_.size()
      && this->stages_[handle.index].enabled;
  }

  ImageId active_input(ColorStageHandle handle) const {
    if (!handle.valid() || handle.index >= this->stages_.size()) {
      return ImageId {};
    }
    return this->stages_[handle.index].active_input;
  }

  ImageId output(ColorStageHandle handle) const {
    if (!handle.valid() || handle.index >= this->stages_.size()) {
      return ImageId {};
    }
    return this->stages_[handle.index].output;
  }

  ImageId resolved_color() const {
    return this->resolved_color_;
  }

  void resolve(RenderGraph& graph, SceneTargets& targets) {
    if (targets.base_hdr_color == ImageId {}) {
      return;
    }
    this->sort_stages();
    ImageId current = targets.base_hdr_color;
    for (const auto index : this->sorted_) {
      Stage& stage = this->stages_[index];
      stage.active_input = current;
      if (stage.enabled) {
        if (stage.bound_input != current) {
          for (const auto id : stage.input_passes) {
            if (auto* pass = graph.pass(id); pass) {
              pass->set_dynamic_read(current);
            }
          }
          stage.bound_input = current;
        }
        this->apply_enabled(graph, stage, true);
        current = stage.output;
      } else {
        this->apply_enabled(graph, stage, false);
      }
    }
    targets.hdr_color = current;
    this->resolved_color_ = current;
    if (!this->consumer_bound_input_.has_value() || *this->consumer_bound_input_ != current) {
      for (const auto id : this->consumers_) {
        if (auto* pass = graph.pass(id); pass) {
          pass->set_dynamic_read(current);
        }
      }
      this->consumer_bound_input_ = current;
    }
  }

private:
  struct Stage {
    int32_t order = 0;
    ImageId output {};
    std::vector<PassId> input_passes;
    std::vector<PassId> controlled_passes;
    ImageId active_input {};
    ImageId bound_input {};
    bool enabled = false;
    std::optional<bool> applied_enabled;
  };

  void sort_stages() {
    if (!this->order_dirty_) {
      return;
    }
    this->sorted_.resize(this->stages_.size());
    for (size_t i = 0; i < this->stages_.size(); ++i) {
      this->sorted_[i] = i;
    }
    std::stable_sort(this->sorted_.begin(), this->sorted_.end(), [this](size_t a, size_t b) {
      return this->stages_[a].order < this->stages_[b].order;
    });
    this->order_dirty_ = false;
  }

  static void apply_enabled(RenderGraph& graph, Stage& stage, bool enabled) {
    if (stage.applied_enabled.has_value() && *stage.applied_enabled == enabled) {
      return;
    }
    for (const auto id : stage.controlled_passes) {
      if (auto* pass = graph.pass(id); pass) {
        pass->set_enabled(enabled);
      }
    }
    stage.applied_enabled = enabled;
  }

  std::vector<Stage> stages_;
  std::vector<size_t> sorted_;
  std::vector<PassId> consumers_;
  std::optional<ImageId> consumer_bound_input_;
  ImageId resolved_color_ {};
  bool order_dirty_ = true;
};

} // namespace hierro
