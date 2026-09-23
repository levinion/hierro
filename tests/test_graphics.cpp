// Regression: attach_pipeline used to fail or invoke UB on success.
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/render_graph.hpp"
#include "hierro/status.hpp"
#include <cstdint>
#include <utility>

#include "check.hpp"

namespace {

hierro::Status run() {
  constexpr uint32_t W = 32, H = 32;

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));
  hierro::MeshData mesh;
  mesh.vertices.resize(3);
  mesh.indices = { 0, 1, 2 };
  ASSIGN_OR_RETURN(auto geometry, r->create_geometry(std::move(mesh)));
  auto address = geometry.address();
  test::check(
    address.verts != 0 && address.indices != 0 && address.index_count == 3,
    "vertex/index buffers upload to device-local memory"
  );
  auto empty = r->create_geometry({});
  test::check(!empty && empty.error().code == hierro::Code::InvalidArgument, "empty mesh rejected");
  hierro::RenderGraph& g = r->graph();

  auto color = g.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = g.add_pass("flat").write(color).clear_color(0.f, 0.f, 0.f, 1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/flat.spv"));
  test::check(pass.pipeline != nullptr, "attach_pipeline sets pipeline");
  pass.on_execute([](hierro::RenderContext& ctx) -> hierro::Status {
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
  test::check(red, "fullscreen triangle is solid red");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  return test::report();
}
