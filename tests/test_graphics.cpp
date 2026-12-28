#include "hierro/hierro.hpp"
// Regression: attach_pipeline used to fail or invoke UB on success.
#include <cmath>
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

  HIERRO_ASSIGN_OR_RETURN(auto r, hierro::Renderer::init_headless({ W, H }));
  const auto sphere = hierro::MeshData::sphere();
  test::check(
    sphere.vertices.size() == (32 + 1) * (16 + 1) && sphere.indices.size() == 32 * 16 * 6,
    "MeshData::sphere has the expected vertex/index counts"
  );
  bool unit_normals = true;
  for (const auto& vertex : sphere.vertices) {
    unit_normals = unit_normals && std::abs(glm::length(vertex.normal) - 1.f) < 0.0001f;
  }
  test::check(unit_normals, "MeshData::sphere normals are unit length");
  bool unit_tangents = true;
  bool orthogonal_tangents = true;
  for (const auto& vertex : sphere.vertices) {
    const glm::vec3 tangent = glm::vec3(vertex.tangent);
    unit_tangents = unit_tangents && std::abs(glm::length(tangent) - 1.f) < 0.0001f;
    orthogonal_tangents =
      orthogonal_tangents && std::abs(glm::dot(tangent, vertex.normal)) < 0.0001f;
  }
  test::check(unit_tangents, "MeshData::sphere tangents are unit length");
  test::check(orthogonal_tangents, "MeshData::sphere tangents are orthogonal to normals");
  bool outward_winding = true;
  for (size_t i = 0; i + 2 < sphere.indices.size(); i += 3) {
    const auto& a = sphere.vertices[sphere.indices[i + 0]];
    const auto& b = sphere.vertices[sphere.indices[i + 1]];
    const auto& c = sphere.vertices[sphere.indices[i + 2]];
    const glm::vec3 face = glm::cross(b.pos - a.pos, c.pos - a.pos);
    if (glm::dot(face, face) < 1e-10f) {
      continue;
    }
    const glm::vec3 normal = a.normal + b.normal + c.normal;
    outward_winding = outward_winding && glm::dot(face, normal) > 0.f;
  }
  test::check(outward_winding, "MeshData::sphere triangles wind outward");

  hierro::BufferDesc tiny_desc;
  tiny_desc.size = 3;
  tiny_desc.usage = hierro::BufferUsage::eStorage;
  HIERRO_ASSIGN_OR_RETURN(auto tiny_buffer, hierro::Buffer::create(*r, tiny_desc));
  test::check(
    tiny_buffer->size() == 3 && tiny_buffer->mapped().size() == 3,
    "buffer reports logical size"
  );
  const uint8_t byte = 0x7f;
  auto out_of_bounds = tiny_buffer->write(3, &byte, 1);
  test::check(!out_of_bounds, "buffer writes reject ranges beyond logical size");

  hierro::MeshData mesh;
  mesh.vertices = {
    { glm::vec3(-1.f, -1.f, 0.f), glm::vec3(1.f, 0.f, 0.f), glm::vec2(0.f, 0.f) },
    { glm::vec3(3.f, -1.f, 0.f), glm::vec3(1.f, 0.f, 0.f), glm::vec2(1.f, 0.f) },
    { glm::vec3(-1.f, 3.f, 0.f), glm::vec3(1.f, 0.f, 0.f), glm::vec2(0.f, 1.f) },
  };
  mesh.indices = { 0, 1, 2 };
  HIERRO_ASSIGN_OR_RETURN(auto geometry, r->create_geometry(std::move(mesh)));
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
  HIERRO_RETURN_IF_ERROR(pass.attach_pipeline("shaders/geometry.spv"));
  test::check(pass.pipeline != nullptr, "attach_pipeline sets pipeline");
  pass.on_execute([address](hierro::RenderContext& ctx) -> hierro::Status {
    ctx.push_data(GeometryPush { address.verts, address.indices });
    ctx.draw(3);
    return hierro::Ok();
  });

  HIERRO_RETURN_IF_ERROR(r->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto snap, r->readback_image(color));
  test::check(snap.width == W && snap.height == H, "readback extent");
  bool red = snap.pixels.size() == size_t(W) * H * 4;
  for (size_t i = 0; red && i < snap.pixels.size(); i += 4) {
    red = snap.pixels[i] == 255 && snap.pixels[i + 1] == 0 && snap.pixels[i + 2] == 0
      && snap.pixels[i + 3] == 255;
  }
  test::check(red, "device-address geometry draws the fullscreen red triangle");

  constexpr uint32_t fixed_width = 16;
  constexpr uint32_t fixed_height = 8;
  auto fixed = g.add_color_target(hierro::Format::eR8G8B8A8Unorm, { fixed_width, fixed_height });
  auto& fixed_pass = g.add_pass("fixed_extent").write(fixed).clear_color(0.f, 0.f, 1.f, 1.f);
  HIERRO_RETURN_IF_ERROR(fixed_pass.attach_pipeline("shaders/geometry.spv"));
  bool fixed_context_extent = false;
  fixed_pass.on_execute(
    [address, &fixed_context_extent](hierro::RenderContext& ctx) -> hierro::Status {
      fixed_context_extent =
        ctx.extent().width == fixed_width && ctx.extent().height == fixed_height;
      ctx.push_data(GeometryPush { address.verts, address.indices });
      ctx.draw(3);
      return hierro::Ok();
    }
  );

  HIERRO_RETURN_IF_ERROR(r->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto fixed_snap, r->readback_image(fixed));
  test::check(
    fixed_snap.width == fixed_width && fixed_snap.height == fixed_height,
    "fixed-extent graphics pass renders at the target extent"
  );
  test::check(
    fixed_context_extent,
    "fixed-extent graphics pass reports the target extent through RenderContext"
  );
  bool fixed_red = fixed_snap.pixels.size() == size_t(fixed_width) * fixed_height * 4;
  for (size_t i = 0; fixed_red && i < fixed_snap.pixels.size(); i += 4) {
    fixed_red = fixed_snap.pixels[i] == 255 && fixed_snap.pixels[i + 1] == 0
      && fixed_snap.pixels[i + 2] == 0 && fixed_snap.pixels[i + 3] == 255;
  }
  test::check(fixed_red, "fixed-extent graphics pass uses the target viewport/scissor");

  hierro::PipelineDesc blend_desc;
  blend_desc.shader = "shaders/geometry.spv";
  blend_desc.color_formats = { hierro::Format::eR8G8B8A8Unorm };
  blend_desc.graphics.blend = hierro::BlendMode::eNone;
  HIERRO_ASSIGN_OR_RETURN(auto* blend_none, r->create_pipeline(blend_desc));
  blend_desc.graphics.blend = hierro::BlendMode::eAlpha;
  HIERRO_ASSIGN_OR_RETURN(auto* blend_alpha, r->create_pipeline(blend_desc));
  test::check(
    blend_none != blend_alpha,
    "pipeline cache distinguishes different graphics pipeline states"
  );

  auto mixed = g.add_color_target(hierro::Format::eR8G8B8A8Unorm, { 8, 8 });
  g.add_pass("mixed_extent").write(fixed, mixed);
  auto mixed_status = r->render_frame();
  test::check(
    !mixed_status && mixed_status.error().code == hierro::Code::InvalidArgument,
    "pass writing targets of different extents is rejected"
  );

  return hierro::Ok();
}

} // namespace

int suite_graphics() {
  HIERRO_EXIT_IF_ERROR(run());
  return 0;
}
