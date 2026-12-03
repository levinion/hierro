#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <hierro/hierro.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>

// A compact showcase of three RenderGraph workloads behind one executable.
// The deferred and life modes open a window; offscreen writes a dependency-free
// PPM image and exits.

namespace {

struct Ubo {
  alignas(16) glm::mat4 model { 1.f };
  alignas(16) glm::mat4 view { 1.f };
  alignas(16) glm::mat4 proj { 1.f };
};

struct alignas(16) GbufferPush {
  hierro::GpuAddress verts = 0;
  hierro::GpuAddress indices = 0;
  hierro::GpuAddress ubo = 0;
  uint32_t tex = 0;
  uint32_t samp = 0;
};

struct PointLight {
  alignas(16) glm::vec4 position { 0.f };
  alignas(16) glm::vec4 color { 0.f };
};

struct alignas(16) LightUbo {
  std::array<PointLight, 8> lights;
  alignas(16) glm::vec4 camera_pos { 0.f };
};

struct alignas(16) LightingPush {
  uint32_t albedo_tex = 0;
  uint32_t normal_tex = 0;
  uint32_t position_tex = 0;
  uint32_t samp = 0;
  hierro::GpuAddress ubo = 0;
};

struct LifePush {
  uint32_t src_img = 0;
  uint32_t dst_img = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t init = 0;
  uint32_t step = 0;
  uint32_t brush_x = 0;
  uint32_t brush_y = 0;
  uint32_t brush_active = 0;
};

struct DisplayPush {
  uint32_t tex = 0;
  uint32_t samp = 0;
};

struct SimState {
  int frame = 0;
  hierro::Extent2D last = {};
  uint32_t brush_x = 0;
  uint32_t brush_y = 0;
  uint32_t brush_active = 0;
};

struct OffscreenState {
  hierro::ImageId color = hierro::INVALID_IMAGE_ID;
};

hierro::Status setup_deferred(hierro::World& world) {
  ASSIGN_OR_RETURN(auto* render, world.require_resource<hierro::RenderDevice>());
  auto& renderer = render->get_renderer();
  auto& graph = render->graph();
  auto& resources = renderer.resources();

  ASSIGN_OR_RETURN(auto mesh_handle, resources.add_mesh("sphere", hierro::MeshData::sphere()));
  ASSIGN_OR_RETURN(auto texture_handle, resources.load_texture("texture", "textures/texture.jpg"));
  ASSIGN_OR_RETURN(auto mesh_address, resources.mesh_address(mesh_handle));
  ASSIGN_OR_RETURN(auto texture, graph.add_texture("texture", texture_handle));
  auto albedo = graph.add_color_target(hierro::Format::eB8G8R8A8Unorm);
  auto normal = graph.add_color_target(hierro::Format::eR16G16B16A16F);
  auto world_pos = graph.add_color_target(hierro::Format::eR16G16B16A16F);
  auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat);

  auto& gpass = graph.add_pass("gbuffer")
                  .read(texture)
                  .write(albedo, normal, world_pos, depth)
                  .clear_color(0.f, 0.f, 0.f, 1.f)
                  .clear_depth(1.f);
  auto& lpass = graph.add_pass("lighting")
                  .read(albedo, normal, world_pos)
                  .write_swapchain()
                  .clear_color(0.02f, 0.02f, 0.03f, 1.f);
  RETURN_IF_ERROR(gpass.attach_pipeline("shaders/render_graph_gbuffer.spv"));
  RETURN_IF_ERROR(lpass.attach_pipeline("shaders/render_graph_lighting.spv"));

  auto* world_ptr = &world;
  gpass.on_execute(
    [world_ptr, mesh_address, texture](hierro::RenderContext& ctx) -> hierro::Status {
      const float t = float(world_ptr->resource<hierro::Time>().elapsed_seconds);
      Ubo ubo {
        .model = glm::scale(
          glm::rotate(glm::mat4(1), t * glm::radians(30.f), glm::vec3(0, 1, 0)),
          glm::vec3(1.5f)
        ),
        .view = glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1)),
        .proj = glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f),
      };
      ubo.proj[1][1] *= -1;
      ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
      ASSIGN_OR_RETURN(auto img, ctx.sampled(texture));
      ctx.push_data(
        GbufferPush { mesh_address.verts, mesh_address.indices, ubo_addr, img.image, img.sampler }
      );
      ctx.draw(mesh_address.index_count);
      return hierro::Ok();
    }
  );

  lpass.on_execute(
    [world_ptr, albedo, normal, world_pos](hierro::RenderContext& ctx) -> hierro::Status {
      const float t = float(world_ptr->resource<hierro::Time>().elapsed_seconds);
      LightUbo ubo;
      for (uint32_t i = 0; i < 8; ++i) {
        const float angle = t * 0.8f + float(i) * 0.78539816339f;
        ubo.lights[i].position = {
          std::cos(angle) * 2.6f,
          1.0f + std::sin(angle * 1.7f) * 0.4f,
          1.0f + std::sin(angle) * 2.6f,
          1.f,
        };
        ubo.lights[i].color = {
          0.5f + 0.5f * std::cos(angle),
          0.5f + 0.5f * std::cos(angle + 2.094f),
          0.5f + 0.5f * std::cos(angle + 4.188f),
          1.f,
        };
      }
      ubo.camera_pos = { 2.f, 2.f, 2.f, 1.f };
      ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
      ASSIGN_OR_RETURN(auto a, ctx.sampled(albedo));
      ASSIGN_OR_RETURN(auto n, ctx.sampled(normal));
      ASSIGN_OR_RETURN(auto p, ctx.sampled(world_pos));
      ctx.push_data(LightingPush { a.image, n.image, p.image, a.sampler, ubo_addr });
      ctx.draw(3);
      return hierro::Ok();
    }
  );
  return hierro::Ok();
}

hierro::Status setup_life(hierro::World& world) {
  ASSIGN_OR_RETURN(auto* render, world.require_resource<hierro::RenderDevice>());
  auto& graph = render->graph();
  auto state_a = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto state_b = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto sim = std::make_shared<SimState>();
  world.insert_resource<std::shared_ptr<SimState>>(sim);

  auto life_step = [sim](hierro::ImageId src, hierro::ImageId dst) {
    return [sim, src, dst](hierro::RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto sampled, ctx.sampled(src));
      ASSIGN_OR_RETURN(uint32_t storage, ctx.storage(dst));
      const bool resized =
        ctx.extent().width != sim->last.width || ctx.extent().height != sim->last.height;
      ctx.push_data(
        LifePush {
          sampled.image,
          storage,
          ctx.extent().width,
          ctx.extent().height,
          (sim->frame == 0 || resized) ? 1u : 0u,
          (sim->frame % 12) == 0 ? 1u : 0u,
          sim->brush_x,
          sim->brush_y,
          sim->brush_active,
        }
      );
      RETURN_IF_ERROR(ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8));
      return hierro::Ok();
    };
  };

  auto& even = graph.add_pass("life_even").read(state_a).write(state_b);
  RETURN_IF_ERROR(even.attach_compute_pipeline("shaders/render_graph_life.spv"));
  even.on_execute(life_step(state_a, state_b));

  auto& odd = graph.add_pass("life_odd").read(state_b).write(state_a);
  RETURN_IF_ERROR(odd.attach_compute_pipeline("shaders/render_graph_life.spv"));
  odd.on_execute(life_step(state_b, state_a));

  auto& show =
    graph.add_pass("show").read(state_a).write_swapchain().clear_color(0.f, 0.f, 0.f, 1.f);
  RETURN_IF_ERROR(show.attach_pipeline("shaders/render_graph_display.spv"));
  show.on_execute([state_a, sim](hierro::RenderContext& ctx) -> hierro::Status {
    ASSIGN_OR_RETURN(auto img, ctx.sampled(state_a));
    ctx.push_data(DisplayPush { img.image, img.sampler });
    ctx.draw(3);
    sim->frame++;
    sim->last = ctx.extent();
    return hierro::Ok();
  });
  return hierro::Ok();
}

hierro::Status update_life_brush(hierro::World& world) {
  auto* input = world.try_resource<hierro::Input>();
  auto* sim = world.try_resource<std::shared_ptr<SimState>>();
  if (!input || !sim || !*sim) {
    return hierro::Ok();
  }
  (*sim)->brush_active = input->pressed(hierro::MouseButton::Left) ? 1u : 0u;
  if ((*sim)->brush_active) {
    const auto position = input->mouse_position();
    auto* window = world.try_resource<hierro::Window>();
    const glm::vec2 scale = window ? window->content_scale() : glm::vec2(1.f);
    (*sim)->brush_x = uint32_t(std::max(0.f, position.x * scale.x));
    (*sim)->brush_y = uint32_t(std::max(0.f, position.y * scale.y));
  }
  return hierro::Ok();
}

hierro::Status setup_offscreen(hierro::World& world) {
  ASSIGN_OR_RETURN(auto* render, world.require_resource<hierro::RenderDevice>());
  auto& renderer = render->get_renderer();
  auto& graph = render->graph();
  auto& resources = renderer.resources();

  ASSIGN_OR_RETURN(auto mesh_handle, resources.add_mesh("sphere", hierro::MeshData::sphere()));
  ASSIGN_OR_RETURN(auto texture_handle, resources.load_texture("texture", "textures/texture.jpg"));
  ASSIGN_OR_RETURN(auto mesh_address, resources.mesh_address(mesh_handle));
  ASSIGN_OR_RETURN(auto texture, graph.add_texture("texture", texture_handle));
  auto color = graph.add_color_target();
  auto depth = graph.add_depth_target();

  auto& pass = graph.add_pass("main")
                 .read(texture)
                 .write(color, depth)
                 .clear_color(0.f, 0.f, 0.f, 1.f)
                 .clear_depth(1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/render_graph_offscreen.spv"));
  pass.on_execute([mesh_address, texture](hierro::RenderContext& ctx) -> hierro::Status {
    Ubo ubo;
    ubo.model = glm::scale(
      glm::rotate(glm::mat4(1), glm::radians(30.f), glm::vec3(0, 0, 1)),
      glm::vec3(1.5f)
    );
    ubo.view = glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1));
    ubo.proj = glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f);
    ubo.proj[1][1] *= -1;
    ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
    ASSIGN_OR_RETURN(auto img, ctx.sampled(texture));
    ctx.push_data(
      GbufferPush { mesh_address.verts, mesh_address.indices, ubo_addr, img.image, img.sampler }
    );
    ctx.draw(mesh_address.index_count);
    return hierro::Ok();
  });
  world.insert_resource<OffscreenState>(OffscreenState { color });
  return hierro::Ok();
}

hierro::Status write_ppm(const std::string& path, const hierro::Snapshot& snapshot) {
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    return hierro::IoError("could not open " + path);
  }
  file << "P6\n" << snapshot.width << ' ' << snapshot.height << "\n255\n";
  for (size_t i = 0; i + 3 < snapshot.pixels.size(); i += 4) {
    file.put(static_cast<char>(snapshot.pixels[i + 0]));
    file.put(static_cast<char>(snapshot.pixels[i + 1]));
    file.put(static_cast<char>(snapshot.pixels[i + 2]));
  }
  if (!file) {
    return hierro::IoError("could not write " + path);
  }
  return hierro::Ok();
}

void print_usage() {
  std::fprintf(
    stderr,
    "usage: render_graph [--mode deferred|life|offscreen]\n"
    "  deferred  (default)  G-buffer + lighting window\n"
    "  life                 Game of Life window\n"
    "  offscreen            textured sphere to offscreen.ppm\n"
  );
}

} // namespace

int main(int argc, char** argv) {
  std::string mode = "deferred";
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument(argv[i]);
    if (argument == "--help") {
      print_usage();
      return 0;
    }
    if (argument == "--mode" && i + 1 < argc) {
      mode = argv[++i];
    } else {
      print_usage();
      return 1;
    }
  }

  if (mode == "offscreen") {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>()
      .add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 800, 600 })
      .add_system(hierro::Stage::Startup, setup_offscreen);
    EXIT_IF_ERROR(app.update());
    ASSIGN_OR_EXIT(auto* render, app.world().require_resource<hierro::RenderDevice>());
    const auto& state = app.world().resource<OffscreenState>();
    ASSIGN_OR_EXIT(auto snapshot, render->get_renderer().snapshot(state.color));
    EXIT_IF_ERROR(write_ppm("offscreen.ppm", snapshot));
    return 0;
  }

  hierro::App app;
  if (mode == "life") {
    app.add_plugin<hierro::InputPlugin>()
      .add_plugin<hierro::WindowPlugin>(hierro::WindowConfig { 800, 600, "Life" })
      .add_plugin<hierro::TimePlugin>()
      .add_plugin<hierro::RenderPlugin>()
      .add_system(hierro::Stage::Startup, setup_life)
      .add_system(hierro::Stage::Update, update_life_brush);
  } else if (mode == "deferred") {
    app.add_plugin<hierro::WindowPlugin>(hierro::WindowConfig { 1280, 720, "Hierro Deferred" })
      .add_plugin<hierro::TimePlugin>()
      .add_plugin<hierro::RenderPlugin>()
      .add_system(hierro::Stage::Startup, setup_deferred);
  } else {
    print_usage();
    return 1;
  }
  EXIT_IF_ERROR(app.run());
  return 0;
}
