#include "hierro/scene2d/compute_canvas_2d_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include <algorithm>
#include <utility>
#include "hierro/scene2d/render_targets_2d.hpp"

namespace hierro {

struct ComputeCanvas2dPlugin::State {
  ImageId images[2] { INVALID_IMAGE_ID, INVALID_IMAGE_ID };
  Pass* passes[2] { nullptr, nullptr };
  uint32_t width = 1;
  uint32_t height = 1;
  uint32_t workgroup_x = 8;
  uint32_t workgroup_y = 8;
  uint64_t frame_index = 0;
};

ComputeCanvas2dPlugin::ComputeCanvas2dPlugin(ComputeCanvas2dConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

ComputeCanvas2dPlugin::~ComputeCanvas2dPlugin() = default;

std::string_view ComputeCanvas2dPlugin::name() const {
  return "compute_canvas_2d";
}

std::vector<PluginId> ComputeCanvas2dPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>() };
}

hierro::Status ComputeCanvas2dPlugin::build(App& app) {
  app.world().ensure_resource<ComputeCanvas2dParams>();
  app.add_system(Stage::RenderExtract, [this](World& world) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return;
    }
    auto& state = *this->state_;
    if (state.images[0] == INVALID_IMAGE_ID || state.images[1] == INVALID_IMAGE_ID) {
      return;
    }
    const uint32_t parity = static_cast<uint32_t>(state.frame_index & 1u);
    const ImageId output = state.images[parity];
    world.ensure_resource<ComputeCanvas2dTargets>().current_output = output;
    if (state.passes[0]) {
      state.passes[0]->set_enabled(parity == 0u);
    }
    if (state.passes[1]) {
      state.passes[1]->set_enabled(parity == 1u);
    }
  });
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    if (this->config_.shader_path.empty()) {
      render->graph().add_diagnostic("compute_canvas_2d skipped: empty shader_path");
      return hierro::Ok();
    }
    if (this->config_.workgroup_x == 0 || this->config_.workgroup_y == 0) {
      return hierro::InvalidArgument(
        "ComputeCanvas2dPlugin: workgroup dimensions must be non-zero"
      );
    }
    auto& graph = render->graph();
    auto& state = *this->state_;
    state.workgroup_x = this->config_.workgroup_x;
    state.workgroup_y = this->config_.workgroup_y;
    const Extent2D extent {
      std::max(this->config_.extent.width, 1u),
      std::max(this->config_.extent.height, 1u),
    };
    state.width = extent.width;
    state.height = extent.height;
    state.images[0] = graph.add_storage_target(this->config_.format, extent);
    state.images[1] = graph.add_storage_target(this->config_.format, extent);
    graph.export_image(state.images[0]);
    graph.export_image(state.images[1]);
    graph.set_debug_name(state.images[0], "scene2d.compute.a");
    graph.set_debug_name(state.images[1], "scene2d.compute.b");
    world.ensure_resource<ComputeCanvas2dTargets>().current_output = state.images[0];
    auto& outputs = world.ensure_resource<RenderOutputs>();
    outputs.ui_readable_images.push_back(state.images[0]);
    outputs.ui_readable_images.push_back(state.images[1]);

    const auto add_pass = [&](uint32_t write_index) -> hierro::Status {
      const ImageId read_image = state.images[1u - write_index];
      const ImageId write_image = state.images[write_index];
      auto& pass = graph.add_pass("scene2d.compute" + std::string(write_index == 0u ? ".a" : ".b"));
      pass.read(read_image);
      pass.write(write_image);
      HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline(this->config_.shader_path, this->config_.entry));
      auto* world_ptr = &world;
      pass.on_execute(
        [this, world_ptr, read_image, write_image, write_index](
          RenderContext& ctx
        ) -> hierro::Status {
          auto& state = *this->state_;
          HIERRO_ASSIGN_OR_RETURN(auto read, ctx.sampled(read_image));
          HIERRO_ASSIGN_OR_RETURN(const uint32_t write_storage, ctx.storage(write_image));
          const auto* time = world_ptr->try_resource<Time>();
          const auto* params = world_ptr->try_resource<ComputeCanvas2dParams>();
          ComputeCanvas2dPush push;
          push.width = state.width;
          push.height = state.height;
          push.frame_index = static_cast<uint32_t>(state.frame_index);
          push.ping_pong = write_index;
          push.read_tex = read.image;
          push.read_samp = read.sampler;
          push.write_storage = write_storage;
          push.time = time ? static_cast<float>(time->elapsed_seconds) : 0.f;
          push.dt = time ? time->delta_seconds : 0.f;
          push.user_ubo_address = params ? params->user_ubo_address : 0u;
          ctx.push_data(push);
          HIERRO_RETURN_IF_ERROR(
            ctx.dispatch_2d(push.width, push.height, state.workgroup_x, state.workgroup_y)
          );
          ++state.frame_index;
          return hierro::Ok();
        }
      );
      state.passes[write_index] = &pass;
      pass.set_enabled(write_index == 0u);
      return hierro::Ok();
    };

    HIERRO_RETURN_IF_ERROR(add_pass(0));
    HIERRO_RETURN_IF_ERROR(add_pass(1));
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
