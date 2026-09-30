// Regression: attach_pipeline used to fail or invoke UB on success.
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/render_graph.hpp"
#include "hierro/renderer/vertex.hpp"
#include "hierro/status.hpp"
#include <cstdint>
#include <utility>
#include <glm/glm.hpp>

#include "check.hpp"

namespace {

struct GeometryPush {
  hierro::GpuAddress verts;
  hierro::GpuAddress indices;
};

hierro::Status run() {
  constexpr uint32_t W = 32, H = 32;

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));
  ASSIGN_OR_RETURN(
    auto tiny_buffer,
    hierro::Buffer::init(
      *r,
      vk::BufferCreateInfo().setSize(3).setUsage(vk::BufferUsageFlagBits::eStorageBuffer)
    )
  );
  test::check(
    tiny_buffer->size() == 3 && tiny_buffer->mapped().size() == 3,
    "buffer reports logical VkBuffer size"
  );
  const uint8_t byte = 0x7f;
  auto out_of_bounds = tiny_buffer->write(3, &byte, 1);
  test::check(!out_of_bounds, "buffer writes reject ranges beyond logical VkBuffer size");

  hierro::MeshData mesh;
  mesh.vertices = {
    { glm::vec3(-1.f, -1.f, 0.f), glm::vec3(1.f, 0.f, 0.f), glm::vec2(0.f, 0.f) },
    { glm::vec3(3.f, -1.f, 0.f), glm::vec3(1.f, 0.f, 0.f), glm::vec2(1.f, 0.f) },
    { glm::vec3(-1.f, 3.f, 0.f), glm::vec3(1.f, 0.f, 0.f), glm::vec2(0.f, 1.f) },
  };
  mesh.indices = { 0, 1, 2 };
  ASSIGN_OR_RETURN(auto geometry, r->create_geometry(std::move(mesh)));
  auto address = geometry.address();
  test::check(
    address.verts != 0 && address.indices != 0 && address.index_count == 3,
    "vertex/index buffers upload to device-local memory"
  );
  auto empty = r->create_geometry({});
  test::check(!empty && empty.error().code == hierro::Code::InvalidArgument, "empty mesh rejected");
  hierro::MeshData invalid_mesh;
  invalid_mesh.vertices.resize(3);
  invalid_mesh.indices = { 0, 1, 3 };
  auto invalid_indices = r->create_geometry(std::move(invalid_mesh));
  test::check(
    !invalid_indices && invalid_indices.error().code == hierro::Code::InvalidArgument,
    "geometry rejects out-of-range indices"
  );
  hierro::RenderGraph& g = r->graph();

  auto color = g.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = g.add_pass("flat").write(color).clear_color(0.f, 0.f, 0.f, 1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/geometry.spv"));
  test::check(pass.pipeline != nullptr, "attach_pipeline sets pipeline");
  pass.on_execute([address](hierro::RenderContext& ctx) -> hierro::Status {
    ctx.push_data(GeometryPush { address.verts, address.indices });
    ctx.draw(3);
    return hierro::Ok();
  });

  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto snap, r->snapshot(color));
  test::check(snap.width == W && snap.height == H, "snapshot extent");
  bool red = snap.pixels.size() == size_t(W) * H * 4;
  for (size_t i = 0; red && i < snap.pixels.size(); i += 4) {
    red = snap.pixels[i] == 255 && snap.pixels[i + 1] == 0 && snap.pixels[i + 2] == 0
      && snap.pixels[i + 3] == 255;
  }
  test::check(red, "device-address geometry draws the fullscreen red triangle");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  return test::report();
}
